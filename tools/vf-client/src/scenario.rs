//! Scenario runner: declarative behaviour tests executed in a fresh headless engine.
//!
//! Phase-1 subset of the format in docs/architecture/09-ai-integration.md (no world yet):
//!
//! ```toml
//! description = "mygame.say validates its arguments and counts lines"
//!
//! [setup]
//! game = "mygame"                 # "none" (default), a name -> <project>/target/debug/game_mygame.dll, or a dll path
//! seed = 42
//! args = []                       # extra vfhost arguments
//! client = "tester"              # name the connection: commands get source "ai:tester" (default "rpc")
//! commands = [ { cmd = "mygame.say", args = { text = "hi" } } ]
//!
//! [[step]]
//! run_ticks = 60
//!
//! [[step]]
//! cmd = "mygame.say"
//! args = { text = "hi", times = 0 }
//! expect_error = "times"          # substring of the error message
//!
//! [[step]]
//! run_until = { query = "resource.get", args = { name = "mygame:stats" }, expect = { value = { heartbeats_min = 5 } }, max_ticks = 300 }
//!
//! [[assert]]
//! query = "resource.get"
//! args = { name = "mygame:stats" }
//! expect = { value = { lines_said = 1 } }
//!
//! [options]
//! allow_errors = false            # fail if the engine logged an error
//! replay = false                  # not played again by `vfctl scenario --replay` (a save that changes on disk)
//! requires = ["gpu"]              # skip (not fail) when the engine has no Vulkan GPU (view.screenshot)
//! ```
//!
//! A `cmd` step may keep parts of its result for later steps and asserts: `save = { hero = "/ids/0" }`
//! (a JSON pointer); the string `"$hero"` in later `args` and `expect` stands for the value.
//!
//! `expect` is a subset match: objects need only the listed keys, arrays need each listed element
//! to match some element. Key suffixes `_min` / `_max` compare numbers; `count`, `count_min`,
//! `count_max` against an array compare its length, index keys look at one element:
//! `pos = { 1_min = 3.9, 1_max = 4.1 }`.

use crate::{Client, LaunchOptions, RpcError};
use serde_json::{Map, Value, json};
use std::path::{Path, PathBuf};
use std::time::Instant;

#[derive(Debug)]
pub struct Report {
    pub name: String,
    pub pass: bool,
    pub tick: u64,
    pub ms: f64,
    pub failures: Vec<String>,
    pub notes: Vec<String>,
    pub log_dir: String,
    /// `world.hash` at the end of the run (compare runs with different `--threads`).
    pub world_hash: Option<String>,
    /// Why the scenario did not run (`[options] requires` not met); it then counts as passed.
    pub skipped: Option<String>,
    /// How to play the journal of the run again (`replay`); None: the scenario says `replay = false`.
    pub replay: Option<LaunchOptions>,
    /// profiler.tick_stats over the steps, when the scenario has `[perf]`.
    pub perf: Option<Value>,
}

/// Overrides for a scenario run.
#[derive(Debug, Default, Clone)]
pub struct RunOptions {
    /// `--threads N` for vfhost (after the scenario's own `args`, so it wins).
    pub threads: Option<u32>,
    /// Fail on `[perf]` thresholds (otherwise they are only reported).
    pub perf: bool,
}

impl Report {
    pub fn to_json(&self) -> Value {
        json!({
            "scenario": self.name,
            "pass": self.pass,
            "tick": self.tick,
            "ms": (self.ms * 10.0).round() / 10.0,
            "failures": self.failures,
            "notes": self.notes,
            "log_dir": self.log_dir,
            "world_hash": self.world_hash,
            "perf": self.perf,
            "skipped": self.skipped,
        })
    }
}

/// Runs one scenario file. `engine_root` locates vfhost; the game, logs and relative paths
/// belong to the project (repository) containing the scenario file.
pub fn run_file(engine_root: &Path, path: &Path) -> Report {
    run_file_with(engine_root, path, &RunOptions::default())
}

/// [`run_file`] with overrides.
pub fn run_file_with(engine_root: &Path, path: &Path, run: &RunOptions) -> Report {
    let project = crate::project_root(path.parent().unwrap_or(Path::new(".")));
    let name =
        path.file_name().and_then(|n| n.to_str()).unwrap_or("scenario").trim_end_matches(".scenario.toml");
    let name = name.to_owned();
    let log_dir = project.join("target").join("vf-scenario-logs").join(&name);
    let mut report = Report {
        name,
        pass: false,
        tick: 0,
        ms: 0.0,
        failures: Vec::new(),
        notes: Vec::new(),
        log_dir: log_dir.display().to_string(),
        world_hash: None,
        perf: None,
        replay: None,
        skipped: None,
    };
    let start = Instant::now();
    if let Err(e) = run_inner(engine_root, &project, path, &log_dir, run, &mut report) {
        report.failures.push(e);
    }
    report.ms = start.elapsed().as_secs_f64() * 1000.0;
    report.pass = report.failures.is_empty();
    report
}

fn run_inner(
    engine_root: &Path,
    project: &Path,
    path: &Path,
    log_dir: &Path,
    run: &RunOptions,
    report: &mut Report,
) -> Result<(), String> {
    let text = std::fs::read_to_string(path).map_err(|e| format!("cannot read {}: {e}", path.display()))?;
    let doc: toml::Table =
        toml::from_str(&text).map_err(|e| format!("{}: invalid TOML: {e}", path.display()))?;
    let doc: Value = serde_json::to_value(doc).map_err(|e| e.to_string())?;

    for key in doc.as_object().map(|o| o.keys().cloned().collect::<Vec<_>>()).unwrap_or_default() {
        if !["name", "description", "setup", "step", "assert", "options", "perf"].contains(&key.as_str()) {
            return Err(format!("unknown top-level key '{key}'"));
        }
    }
    let setup = doc.get("setup").cloned().unwrap_or(json!({}));
    for key in setup.as_object().into_iter().flat_map(|o| o.keys()) {
        if !["game", "seed", "args", "client", "commands"].contains(&key.as_str()) {
            return Err(format!("unknown key '{key}' in [setup]"));
        }
    }
    let game = setup["game"].as_str().unwrap_or("none");
    let mut opts = LaunchOptions::new(engine_root, crate::resolve_game(project, game), project);
    opts.log_dir = log_dir.to_path_buf();
    // Relative paths in a scenario (model files, recipes) mean: from the root of its project.
    opts.cwd = Some(project.to_path_buf());
    opts.seed = setup["seed"].as_u64();
    opts.extra_args = setup["args"]
        .as_array()
        .map(|a| a.iter().filter_map(|v| v.as_str().map(str::to_owned)).collect())
        .unwrap_or_default();
    opts.extra_args.push("--no-hot-reload".into());
    if let Some(n) = run.threads {
        opts.extra_args.push("--threads".into());
        opts.extra_args.push(n.to_string());
    }

    if doc["options"]["replay"].as_bool().unwrap_or(true) {
        report.replay = Some(replay_options(&opts, &log_dir.join("commands.jsonl"), &log_dir.join("replay")));
    }
    // Worlds that the last run left (saves.*).
    let _ = std::fs::remove_dir_all(log_dir.join("saves"));
    let mut client = Client::launch(&opts).map_err(|e| format!("launch: {e}"))?;
    if let Some(name) = setup["client"].as_str() {
        client.identify(name).map_err(|e| format!("setup.client: {e}"))?;
    }

    // [options] requires: capabilities of the machine; without them the scenario is skipped.
    for need in doc["options"]["requires"].as_array().cloned().unwrap_or_default() {
        match need.as_str() {
            Some("gpu") => {
                if let Err(e) = client.call("gpu.info", json!({})) {
                    report.skipped = Some(format!("needs a Vulkan GPU: {e}"));
                    client.close();
                    return Ok(());
                }
            }
            other => {
                return Err(format!("[options] requires: unknown capability {other:?} (known: \"gpu\")"));
            }
        }
    }

    for (i, c) in setup["commands"].as_array().cloned().unwrap_or_default().iter().enumerate() {
        let cmd = c["cmd"].as_str().ok_or(format!("setup.commands[{i}]: missing 'cmd'"))?;
        client
            .call(cmd, c.get("args").cloned().unwrap_or(json!({})))
            .map_err(|e| format!("setup.commands[{i}] {cmd}: {e}"))?;
    }

    if doc.get("perf").is_some() {
        // [perf] measures only the steps, not the launch and setup.
        client.call("profiler.tick_stats", json!({ "reset": true })).map_err(|e| format!("[perf]: {e}"))?;
    }
    let mut saved = Map::new();
    for (i, step) in doc["step"].as_array().cloned().unwrap_or_default().iter().enumerate() {
        if let Err(e) = with_saved(step, &saved).and_then(|s| run_step(&mut client, &s, &mut saved)) {
            report.failures.push(format!("step[{i}]: {e}"));
            break; // later steps usually depend on earlier ones
        }
    }

    if let Some(perf) = doc.get("perf") {
        check_perf(&mut client, perf, run.perf, report)?;
    }

    if report.failures.is_empty() {
        for (i, a) in doc["assert"].as_array().cloned().unwrap_or_default().iter().enumerate() {
            let a = &with_saved(a, &saved).map_err(|e| format!("assert[{i}]: {e}"))?;
            let query = a["query"].as_str().ok_or(format!("assert[{i}]: missing 'query'"))?;
            let result = client.call(query, a.get("args").cloned().unwrap_or(json!({})));
            match result {
                Ok(v) => {
                    if let Err(e) = matches(a.get("expect").unwrap_or(&json!({})), &v, "") {
                        report.failures.push(format!("assert[{i}] {query}: {e}; actual: {v}"));
                    }
                }
                Err(e) => report.failures.push(format!("assert[{i}] {query}: {e}")),
            }
        }
    }

    report.tick = client.call("sim.status", json!({})).ok().and_then(|v| v["tick"].as_u64()).unwrap_or(0);
    report.world_hash =
        client.call("world.hash", json!({})).ok().and_then(|v| v["hash"].as_str().map(str::to_owned));
    let allow_errors = doc["options"]["allow_errors"].as_bool().unwrap_or(false);
    if !allow_errors && let Ok(v) = client.call("log.read", json!({ "level": "error", "limit": 5 })) {
        for r in v["records"].as_array().cloned().unwrap_or_default() {
            report.failures.push(format!("engine logged an error at tick {}: {}", r["tick"], r["msg"]));
        }
    }
    client.close();
    Ok(())
}

/// The options of a run, to play its journal in a fresh engine.
fn replay_options(run: &LaunchOptions, journal: &Path, log_dir: &Path) -> LaunchOptions {
    let mut opts = run.clone();
    opts.seed = None; // the journal knows it
    opts.log_dir = log_dir.to_path_buf();
    opts.extra_args.extend(["--replay".into(), journal.display().to_string()]);
    opts
}

/// Plays a journal to its end, or to tick `until` of the run. Returns `replay.status` with the
/// `world.hash` added as `hash`; the engine is still there for questions.
pub fn play(opts: &LaunchOptions, until: Option<u64>) -> Result<(Client, Value), String> {
    let mut client = Client::launch(opts).map_err(|e| format!("launch: {e}"))?;
    loop {
        let mut status = client.call("replay.status", json!({})).map_err(|e| e.to_string())?;
        let ran = status["ticks"].as_u64().unwrap_or(0);
        let left = until.map_or(1000, |u| u.saturating_sub(ran)).min(1000);
        if status["playing"] != json!(true) || left == 0 {
            let hash = client.call("world.hash", json!({})).map_err(|e| e.to_string())?;
            status["hash"] = hash["hash"].clone();
            return Ok((client, status));
        }
        let left = left.min(status["end"].as_u64().unwrap_or(0).saturating_sub(ran)).max(1);
        client.call("sim.step", json!({ "ticks": left })).map_err(|e| e.to_string())?;
    }
}

/// Plays the journal of a finished scenario: the world must end with the same hash.
pub fn check_replay(opts: &LaunchOptions, want: &str) -> Result<(), String> {
    let (client, status) = play(opts, None)?;
    client.close();
    if status["failed"] != json!(0) {
        return Err(format!("replay: {} command(s) failed: {}", status["failed"], status["first_failure"]));
    }
    if status["hash"].as_str() != Some(want) {
        return Err(format!(
            "replay: world.hash {} instead of {want}; notes {}",
            status["hash"], status["notes"]
        ));
    }
    Ok(())
}

/// `v` with every string "$name" replaced by the saved value.
fn with_saved(v: &Value, saved: &Map<String, Value>) -> Result<Value, String> {
    Ok(match v {
        Value::String(s) if s.starts_with('$') => {
            saved.get(&s[1..]).cloned().ok_or(format!("'{s}' was not saved by an earlier step"))?
        }
        Value::Array(a) => Value::Array(a.iter().map(|x| with_saved(x, saved)).collect::<Result<_, _>>()?),
        Value::Object(o) => Value::Object(
            o.iter().map(|(k, x)| Ok((k.clone(), with_saved(x, saved)?))).collect::<Result<_, String>>()?,
        ),
        other => other.clone(),
    })
}

fn run_step(client: &mut Client, step: &Value, saved: &mut Map<String, Value>) -> Result<(), String> {
    if let Some(n) = step.get("run_ticks") {
        let n = n.as_u64().ok_or("run_ticks must be a positive integer")?;
        let mut left = n;
        while left > 0 {
            let chunk = left.min(100_000);
            client.call("sim.step", json!({ "ticks": chunk })).map_err(|e| e.to_string())?;
            left -= chunk;
        }
        return Ok(());
    }
    if let Some(until) = step.get("run_until") {
        let query = until["query"].as_str().ok_or("run_until: missing 'query'")?;
        let args = until.get("args").cloned().unwrap_or(json!({}));
        let expect = until.get("expect").ok_or("run_until: missing 'expect'")?;
        let max_ticks = until["max_ticks"].as_u64().ok_or("run_until: missing 'max_ticks'")?;
        let every = until["every"].as_u64().unwrap_or(1).max(1);
        let mut ran = 0;
        loop {
            let v = client.call(query, args.clone()).map_err(|e| e.to_string())?;
            let check = matches(expect, &v, "");
            if check.is_ok() {
                return Ok(());
            }
            if ran >= max_ticks {
                return Err(format!(
                    "run_until: condition not met after {max_ticks} ticks: {}; last {query}: {v}",
                    check.unwrap_err()
                ));
            }
            let n = every.min(max_ticks - ran);
            client.call("sim.step", json!({ "ticks": n })).map_err(|e| e.to_string())?;
            ran += n;
        }
    }
    let cmd = step["cmd"].as_str().ok_or("a step needs run_ticks, run_until or cmd")?;
    let result = client.call(cmd, step.get("args").cloned().unwrap_or(json!({})));
    if let (Ok(v), Some(names)) = (&result, step.get("save")) {
        for (name, path) in names.as_object().ok_or("save must be a table")? {
            let value = path.as_str().and_then(|p| v.pointer(p));
            let value = value.ok_or(format!("{cmd}: save: no {path} in {v}"))?;
            saved.insert(name.clone(), value.clone());
        }
    }
    match (result, step.get("expect_error")) {
        (Ok(v), None) => match step.get("expect") {
            Some(exp) => matches(exp, &v, "").map_err(|e| format!("{cmd}: {e}; actual: {v}")),
            None => Ok(()),
        },
        (Ok(v), Some(_)) => Err(format!("{cmd}: expected an error, got {v}")),
        (Err(e), None) => Err(format!("{cmd}: {e}")),
        (Err(e), Some(want)) => check_error(cmd, &e, want),
    }
}

fn check_error(cmd: &str, e: &RpcError, want: &Value) -> Result<(), String> {
    let want = want.as_str().ok_or("expect_error must be a string")?;
    let text = e.to_string();
    if text.contains(want) { Ok(()) } else { Err(format!("{cmd}: error '{text}' does not contain '{want}'")) }
}

/// `[perf]`: thresholds on the wall-clock tick time of the scenario's steps (profiler.tick_stats).
/// Enforced only with `RunOptions::perf` (`vfctl scenario --perf`); otherwise the measurement is
/// a note, so that ordinary runs on a busy machine do not fail on timing.
fn check_perf(client: &mut Client, perf: &Value, enforce: bool, report: &mut Report) -> Result<(), String> {
    const KEYS: [(&str, &str); 3] =
        [("max_tick_ms_mean", "mean_ms"), ("max_tick_ms_p99", "p99_ms"), ("max_tick_ms_max", "max_ms")];
    let table = perf.as_object().ok_or("[perf] must be a table")?;
    for key in table.keys() {
        if !KEYS.iter().any(|(k, _)| k == key) {
            return Err(format!(
                "[perf]: unknown key '{key}' (known: max_tick_ms_mean, max_tick_ms_p99, max_tick_ms_max)"
            ));
        }
    }
    let stats = client.call("profiler.tick_stats", json!({})).map_err(|e| format!("[perf]: {e}"))?;
    let mut summary = Vec::new();
    for (key, field) in KEYS {
        let Some(limit) = table.get(key) else { continue };
        let limit = limit.as_f64().ok_or(format!("[perf] {key} must be a number"))?;
        let value = stats[field].as_f64().unwrap_or(0.0);
        summary.push(format!("{field} {value:.3} (limit {limit})"));
        if value > limit && enforce {
            report.failures.push(format!(
                "[perf] {key}: tick {field} = {value:.3} ms > {limit} ms over {} ticks with {} threads",
                stats["sampled"], stats["threads"]
            ));
        }
    }
    let mode = if enforce { "enforced" } else { "measured, enforced with --perf" };
    report.notes.push(format!("[perf] {}: {}", mode, summary.join(", ")));
    report.perf = Some(stats);
    Ok(())
}

/// Subset match of `expected` against `actual`. Err describes the first mismatch with a path.
pub fn matches(expected: &Value, actual: &Value, path: &str) -> Result<(), String> {
    match expected {
        Value::Object(exp) => match_object(exp, actual, path),
        Value::Array(exp) => {
            let act = actual.as_array().ok_or(format!("{}: expected an array", show(path)))?;
            for (i, e) in exp.iter().enumerate() {
                if !act.iter().any(|a| matches(e, a, "").is_ok()) {
                    return Err(format!("{}[{i}]: no element matches {e}", show(path)));
                }
            }
            Ok(())
        }
        Value::Number(n) => {
            let ok = actual
                .as_f64()
                .zip(n.as_f64())
                .is_some_and(|(a, b)| (a - b).abs() <= 1e-9 * b.abs().max(1.0));
            if ok { Ok(()) } else { Err(format!("{}: expected {n}, got {actual}", show(path))) }
        }
        _ => {
            if expected == actual {
                Ok(())
            } else {
                Err(format!("{}: expected {expected}, got {actual}", show(path)))
            }
        }
    }
}

fn match_object(exp: &Map<String, Value>, actual: &Value, path: &str) -> Result<(), String> {
    for (k, v) in exp {
        let sub = if path.is_empty() { k.clone() } else { format!("{path}.{k}") };
        let index = k.trim_end_matches("_min").trim_end_matches("_max").parse::<usize>();
        if let (Some(arr), Ok(i)) = (actual.as_array(), index) {
            let item = arr.get(i).ok_or(format!("{sub}: array has {} elements", arr.len()))?;
            let one = Map::from_iter([(k.clone(), v.clone())]);
            match_object(&one, &json!({ i.to_string(): item }), path)?;
            continue;
        }
        if let Some(arr) = actual.as_array() {
            let len = arr.len() as f64;
            let n = v.as_f64().ok_or(format!("{sub}: expected a number"))?;
            let ok = match k.as_str() {
                "count" => len == n,
                "count_min" => len >= n,
                "count_max" => len <= n,
                _ => {
                    return Err(format!(
                        "{}: is an array; only count, count_min, count_max and an index (0, 0_min) apply",
                        show(path)
                    ));
                }
            };
            if !ok {
                return Err(format!("{sub}: array has {len} elements"));
            }
            continue;
        }
        let obj = actual.as_object().ok_or(format!("{}: expected an object, got {actual}", show(path)))?;
        if let Some(a) = obj.get(k) {
            matches(v, a, &sub)?;
            continue;
        }
        let bound =
            k.strip_suffix("_min").map(|b| (b, true)).or_else(|| k.strip_suffix("_max").map(|b| (b, false)));
        match bound.and_then(|(base, is_min)| obj.get(base).map(|a| (a, is_min))) {
            Some((a, is_min)) => {
                let (a, b) = (a.as_f64(), v.as_f64());
                let ok = matches!((a, b), (Some(a), Some(b)) if if is_min { a >= b } else { a <= b });
                if !ok {
                    return Err(format!(
                        "{sub}: bound {v} not satisfied by {}",
                        a.map_or("?".into(), |x| x.to_string())
                    ));
                }
            }
            None => return Err(format!("{sub}: missing")),
        }
    }
    Ok(())
}

fn show(path: &str) -> &str {
    if path.is_empty() { "result" } else { path }
}

/// Collects `*.scenario.toml` files under `p` (a file or a directory, recursively).
pub fn collect_files(p: &Path, out: &mut Vec<PathBuf>) -> Result<(), String> {
    if p.is_dir() {
        for e in std::fs::read_dir(p).map_err(|e| format!("{}: {e}", p.display()))? {
            collect_files(&e.map_err(|e| e.to_string())?.path(), out)?;
        }
    } else if p.is_file() {
        if p.to_string_lossy().ends_with(".scenario.toml") {
            out.push(p.to_path_buf());
        }
    } else {
        return Err(format!("{} does not exist", p.display()));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{matches, with_saved};
    use serde_json::json;

    #[test]
    fn saved_values() {
        let saved = json!({ "hero": 7 });
        let step = json!({ "args": { "to": "$hero", "ids": ["$hero", "x"] } });
        let want = json!({ "args": { "to": 7, "ids": [7, "x"] } });
        assert_eq!(with_saved(&step, saved.as_object().unwrap()).unwrap(), want);
        assert!(with_saved(&json!("$nobody"), saved.as_object().unwrap()).is_err());
    }

    #[test]
    fn subset_object_and_bounds() {
        let actual = json!({ "tick": 60, "value": { "heartbeats": 2, "x": "y" }, "records": [{ "msg": "a" }, { "msg": "b" }] });
        assert!(matches(&json!({ "tick": 60 }), &actual, "").is_ok());
        assert!(
            matches(&json!({ "value": { "heartbeats_min": 2, "heartbeats_max": 2 } }), &actual, "").is_ok()
        );
        assert!(matches(&json!({ "value": { "heartbeats_min": 3 } }), &actual, "").is_err());
        assert!(matches(&json!({ "records": [{ "msg": "b" }] }), &actual, "").is_ok());
        assert!(matches(&json!({ "records": { "count": 2 } }), &actual, "").is_ok());
        assert!(matches(&json!({ "records": { "count_min": 3 } }), &actual, "").is_err());
        let pos = json!({ "pos": [1.0, 3.99, 0.0] });
        assert!(matches(&json!({ "pos": { "1_min": 3.9, "1_max": 4.1, "0": 1.0 } }), &pos, "").is_ok());
        assert!(matches(&json!({ "pos": { "1_min": 4.0 } }), &pos, "").is_err());
        assert!(matches(&json!({ "pos": { "3": 0 } }), &pos, "").is_err());
        assert!(matches(&json!({ "missing": 1 }), &actual, "").is_err());
        assert!(matches(&json!({ "tick": 60.0 }), &actual, "").is_ok());
    }
}
