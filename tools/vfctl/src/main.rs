//! vfctl — control a VoxForge engine from the command line (people, scripts, AI agents via Bash).
//!
//! Connects to the engine named in `.vf/rpc.json` (written by `vfhost` when RPC is on, which is
//! the default in dev builds). Output is JSON on stdout; errors go to stderr with exit code 1.

use serde_json::{Value, json};
use std::path::{Path, PathBuf};
use std::process::{Command, ExitCode, Stdio};
use std::time::{Duration, Instant};
use vf_client::{
    Client, LaunchOptions, client_name, current_project, default_game, engine_root, pretty, resolve_game,
    scenario,
};

const USAGE: &str = "\
usage: vfctl [--rpc-file <path>] [--client <name>] <command> [args]

--client (or $VF_CLIENT) names this connection: the engine records its commands with source
ai:<name> in the command journal and model history (for example --client claude).

Paths are relative to the current project (the Cargo workspace you are in: the engine or a
game repository). vfhost comes from the engine checkout (VF_ENGINE_DIR or where vfctl was built).
Games: \"none\", a name (<project>/target/debug/game_<name>.dll) or a dll path; default $VF_GAME.

Talk to a running engine (default rpc file: <project>/.vf/rpc.json):
  status                         engine.status
  call <method> [json-params]    any command or query, e.g. vfctl call sim.step '{\"ticks\":30}'
  list [prefix]                  commands and queries (cmd.list)
  describe <name>                full description and params schema (cmd.describe)
  step [n]                       pause and run n ticks (default 1)
  pause | resume                 simulation control
  log [--level L] [--module M] [--contains S] [--limit N] [--follow]
  shutdown                       stop the engine

Start an engine in the background (window unless --headless; RPC on a free port):
  launch [--game <game>] [--headless] [--paused] [--config dev|debug|release] [-- vfhost args]

Run scenario tests in fresh headless engines (JSON report, exit 1 on failure):
  scenario [--threads N] [--perf] [--replay] <file.scenario.toml | dir>...
                                                       (--threads overrides vfhost threads;
                                                       --replay plays the journal of each one again and
                                                       compares world.hash;
                                                       --perf fails on [perf] tick-time limits;
                                                       the summary line ends with world.hash)

Play the command journal of another run again in a fresh headless engine (docs/architecture/03):
  replay <commands.jsonl> [--until N] [--game <game>] [-- vfhost args]
                                 prints replay.status and world.hash; game and content packs come from the
                                 journal. To look around at tick N: vfctl launch --headless --paused
                                 -- --replay <journal>, then vfctl step N

Generate the command reference (commands.{md,json}):
  dump-api [--game <game>] [--out dir]      (default out: <project>/docs/generated)
";

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    match run(args) {
        Ok(code) => code,
        Err(e) => {
            eprintln!("vfctl: {e}");
            ExitCode::from(1)
        }
    }
}

fn engine() -> Result<PathBuf, String> {
    engine_root().ok_or_else(|| "cannot find the VoxForge engine checkout (set VF_ENGINE_DIR)".to_owned())
}

fn run(mut args: Vec<String>) -> Result<ExitCode, String> {
    let mut rpc_file: Option<PathBuf> = None;
    let mut client = std::env::var("VF_CLIENT").ok().filter(|s| !s.is_empty());
    while let Some(opt) = args.first().map(String::as_str) {
        match opt {
            "--rpc-file" => {
                if args.len() < 2 {
                    return Err("--rpc-file requires a path".into());
                }
                rpc_file = Some(PathBuf::from(args.remove(1)));
                args.remove(0);
            }
            "--client" => {
                if args.len() < 2 {
                    return Err("--client requires a name".into());
                }
                client = Some(args.remove(1));
                args.remove(0);
            }
            _ => break,
        }
    }
    let Some(cmd) = args.first().cloned() else {
        print!("{USAGE}");
        return Ok(ExitCode::from(2));
    };
    let rest = &args[1..];
    let rpc_path = || -> Result<PathBuf, String> {
        match &rpc_file {
            Some(p) => Ok(p.clone()),
            None => Ok(current_project().join(".vf").join("rpc.json")),
        }
    };
    let connect = || -> Result<Client, String> {
        let mut c = Client::attach(&rpc_path()?).map_err(|e| e.to_string())?;
        if let Some(name) = &client {
            c.identify(&client_name(name)).map_err(|e| e.to_string())?;
        }
        Ok(c)
    };
    let print_call = |method: &str, params: Value| -> Result<ExitCode, String> {
        let mut c = connect()?;
        let v = c.call(method, params).map_err(|e| e.to_string())?;
        println!("{}", pretty(&v));
        Ok(ExitCode::SUCCESS)
    };

    match cmd.as_str() {
        "help" | "--help" | "-h" => {
            print!("{USAGE}");
            Ok(ExitCode::SUCCESS)
        }
        "status" => print_call("engine.status", json!({})),
        "call" => {
            let method = rest.first().ok_or("call needs a method name (see vfctl list)")?;
            let params = match rest.get(1) {
                Some(p) => serde_json::from_str(p).map_err(|e| format!("params are not valid JSON: {e}"))?,
                None => json!({}),
            };
            print_call(method, params)
        }
        "list" => {
            let mut c = connect()?;
            let prefix = rest.first().cloned().unwrap_or_default();
            let v = c.call("cmd.list", json!({ "prefix": prefix })).map_err(|e| e.to_string())?;
            for item in v.as_array().cloned().unwrap_or_default() {
                println!(
                    "{:<24} {:<8} {}",
                    item["name"].as_str().unwrap_or(""),
                    item["kind"].as_str().unwrap_or(""),
                    item["doc"].as_str().unwrap_or("")
                );
            }
            Ok(ExitCode::SUCCESS)
        }
        "describe" => {
            let name = rest.first().ok_or("describe needs a command name")?;
            print_call("cmd.describe", json!({ "name": name }))
        }
        "step" => {
            let ticks: u64 = match rest.first() {
                Some(n) => n.parse().map_err(|_| format!("'{n}' is not a tick count"))?,
                None => 1,
            };
            print_call("sim.step", json!({ "ticks": ticks }))
        }
        "pause" => print_call("sim.pause", json!({})),
        "resume" => print_call("sim.resume", json!({})),
        "shutdown" => print_call("engine.shutdown", json!({})),
        "log" => log(connect()?, rest),
        "launch" => launch(rest, &rpc_path()?),
        "scenario" => scenarios(rest),
        "replay" => replay(rest),
        "dump-api" => dump_api(rest),
        other => Err(format!("unknown command '{other}'\n{USAGE}")),
    }
}

fn log(mut c: Client, args: &[String]) -> Result<ExitCode, String> {
    let mut params = serde_json::Map::new();
    let mut follow = false;
    let mut i = 0;
    while i < args.len() {
        let value = |i: usize| args.get(i + 1).cloned().ok_or(format!("{} requires a value", args[i]));
        match args[i].as_str() {
            "--level" => params.insert("level".into(), json!(value(i)?)),
            "--module" => params.insert("module".into(), json!(value(i)?)),
            "--contains" => params.insert("contains".into(), json!(value(i)?)),
            "--limit" => {
                params.insert("limit".into(), json!(value(i)?.parse::<u64>().map_err(|e| e.to_string())?))
            }
            "--follow" | "-f" => {
                follow = true;
                i += 1;
                continue;
            }
            other => return Err(format!("log: unknown option '{other}'")),
        };
        i += 2;
    }
    loop {
        let v = c.call("log.read", Value::Object(params.clone())).map_err(|e| e.to_string())?;
        for r in v["records"].as_array().cloned().unwrap_or_default() {
            println!(
                "[tick {:>6}] {:<5} {}: {}",
                r["tick"],
                r["level"].as_str().unwrap_or(""),
                r["module"].as_str().unwrap_or(""),
                r["msg"].as_str().unwrap_or("")
            );
        }
        if !follow {
            return Ok(ExitCode::SUCCESS);
        }
        params.insert("since_seq".into(), v["next_seq"].clone());
        std::thread::sleep(Duration::from_millis(250));
    }
}

fn launch(args: &[String], rpc_file: &Path) -> Result<ExitCode, String> {
    let engine = engine()?;
    let project = current_project();
    let mut game = default_game();
    let mut config = "dev".to_owned();
    let mut extra: Vec<String> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--game" => {
                game = args.get(i + 1).cloned().ok_or("--game requires a value")?;
                i += 1;
            }
            "--config" => {
                config = args.get(i + 1).cloned().ok_or("--config requires a value")?;
                i += 1;
            }
            "--headless" | "--paused" => extra.push(args[i].clone()),
            "--" => {
                extra.extend(args[i + 1..].iter().cloned());
                break;
            }
            other => return Err(format!("launch: unknown option '{other}' (pass engine flags after --)")),
        }
        i += 1;
    }
    let host = vf_client::host_path(&engine, &config);
    if !host.is_file() {
        return Err(format!(
            "engine not found at {} (build the engine: cargo xtask build in VoxForgeGame)",
            host.display()
        ));
    }
    let _ = std::fs::remove_file(rpc_file);
    stop_std_handle_inheritance();
    let mut cmd = Command::new(&host);
    cmd.current_dir(&project);
    if let Some(g) = resolve_game(&project, &game) {
        cmd.arg("--game").arg(g);
    }
    cmd.arg("--rpc")
        .arg("0")
        .arg("--rpc-file")
        .arg(rpc_file)
        .args(&extra)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const DETACHED_PROCESS: u32 = 0x0000_0008;
        const CREATE_NEW_PROCESS_GROUP: u32 = 0x0000_0200;
        cmd.creation_flags(DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP);
    }
    let child = cmd.spawn().map_err(|e| format!("cannot start {}: {e}", host.display()))?;
    let deadline = Instant::now() + Duration::from_secs(15);
    while Instant::now() < deadline {
        if rpc_file.is_file()
            && let Ok(mut c) = Client::attach(rpc_file)
        {
            let status = c.call("engine.status", json!({})).map_err(|e| e.to_string())?;
            println!("{}", pretty(&json!({ "pid": child.id(), "rpc_file": rpc_file, "status": status })));
            return Ok(ExitCode::SUCCESS);
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    Err(format!(
        "engine did not start within 15 s; see {}",
        project.join("logs").join("latest.jsonl").display()
    ))
}

/// Windows hands every inheritable handle to a child, not only the ones given to `Command`. If
/// our stdout is a pipe (`vfctl launch | grep ...`), the long-lived engine would keep it open and
/// the reader would never see EOF. Make our std handles non-inheritable before spawning it.
#[cfg(windows)]
fn stop_std_handle_inheritance() {
    use std::os::windows::io::AsRawHandle;
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn SetHandleInformation(handle: *mut std::ffi::c_void, mask: u32, flags: u32) -> i32;
    }
    const HANDLE_FLAG_INHERIT: u32 = 1;
    let handles = [
        std::io::stdin().as_raw_handle(),
        std::io::stdout().as_raw_handle(),
        std::io::stderr().as_raw_handle(),
    ];
    for h in handles {
        if !h.is_null() {
            // SAFETY: a valid (or null-checked) handle owned by this process; only a flag changes.
            unsafe { SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0) };
        }
    }
}

#[cfg(not(windows))]
fn stop_std_handle_inheritance() {}

fn replay(args: &[String]) -> Result<ExitCode, String> {
    let project = current_project();
    let journal = args.first().filter(|a| !a.starts_with("--")).ok_or("replay needs a commands.jsonl")?;
    let mut opts = LaunchOptions::new(&engine()?, None, &project);
    let mut until = None;
    let mut i = 1;
    while i < args.len() {
        let value = args.get(i + 1).ok_or(format!("{} requires a value", args[i]));
        match args[i].as_str() {
            "--until" => until = Some(value?.parse().map_err(|_| "--until: not a tick count".to_owned())?),
            "--game" => opts.game = resolve_game(&project, value?),
            "--" => {
                opts.extra_args.extend(args[i + 1..].iter().cloned());
                break;
            }
            other => return Err(format!("replay: unknown option '{other}'")),
        }
        i += 2;
    }
    opts.log_dir = project.join("target").join("vf-replay-logs");
    opts.extra_args.extend(["--no-hot-reload".into(), "--replay".into(), journal.clone()]);
    let (client, status) = scenario::play(&opts, until)?;
    client.close();
    println!("{}", pretty(&status));
    Ok(if status["failed"] == json!(0) { ExitCode::SUCCESS } else { ExitCode::from(1) })
}

/// Plays the journals of the scenarios that passed, a few at a time (a replay writes only its logs).
fn check_replays(reports: &[scenario::Report]) -> bool {
    let jobs: Vec<_> = reports
        .iter()
        .filter(|r| r.pass && r.skipped.is_none())
        .filter_map(|r| Some((r.name.as_str(), r.replay.as_ref()?, r.world_hash.as_deref()?)))
        .collect();
    let next = std::sync::atomic::AtomicUsize::new(0);
    let failed = std::sync::atomic::AtomicUsize::new(0);
    std::thread::scope(|s| {
        for _ in 0..4 {
            s.spawn(|| {
                while let Some((name, opts, hash)) =
                    jobs.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed))
                {
                    if let Err(e) = scenario::check_replay(opts, hash) {
                        failed.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                        eprintln!("FAIL {name}: {e}");
                    }
                }
            });
        }
    });
    let failed = failed.into_inner();
    eprintln!("replayed {} scenarios, {} with another world.hash or failed commands", jobs.len(), failed);
    failed == 0
}

fn scenarios(args: &[String]) -> Result<ExitCode, String> {
    let engine = engine()?;
    let mut run = scenario::RunOptions::default();
    let mut replays = false;
    let mut paths = Vec::new();
    let mut i = 0;
    while i < args.len() {
        if args[i] == "--perf" {
            run.perf = true;
            i += 1;
        } else if args[i] == "--replay" {
            replays = true;
            i += 1;
        } else if args[i] == "--threads" {
            let v = args.get(i + 1).ok_or("--threads requires a value")?;
            run.threads = Some(v.parse().map_err(|_| format!("--threads: invalid number '{v}'"))?);
            i += 2;
        } else {
            paths.push(PathBuf::from(&args[i]));
            i += 1;
        }
    }
    let mut files = Vec::new();
    let inputs: Vec<PathBuf> =
        if paths.is_empty() { vec![current_project().join("scenarios")] } else { paths };
    for p in inputs {
        scenario::collect_files(&p, &mut files)?;
    }
    if files.is_empty() {
        return Err("no *.scenario.toml files found".into());
    }
    files.sort();
    let mut all_pass = true;
    let mut done = Vec::new();
    for f in &files {
        let r = scenario::run_file_with(&engine, f, &run);
        eprintln!(
            "{} {} ({:.0} ms, tick {}, hash {})",
            if r.skipped.is_some() {
                "SKIP"
            } else if r.pass {
                "PASS"
            } else {
                "FAIL"
            },
            r.name,
            r.ms,
            r.tick,
            r.world_hash.as_deref().unwrap_or("-")
        );
        if let Some(why) = &r.skipped {
            eprintln!("     skipped: {why}");
        }
        for failure in &r.failures {
            eprintln!("     {failure}");
        }
        all_pass &= r.pass;
        done.push(r);
    }
    all_pass &= !replays || check_replays(&done);
    let reports: Vec<Value> = done.iter().map(scenario::Report::to_json).collect();
    println!("{}", pretty(&json!({ "pass": all_pass, "scenarios": reports })));
    Ok(if all_pass { ExitCode::SUCCESS } else { ExitCode::from(1) })
}

// ------------------------------------------------------------------------------------------ dump-api

/// Launches a headless engine with the game, reads the full command registry and writes
/// `commands.json` + `commands.md` (`<project>/docs/generated` by default).
fn dump_api(args: &[String]) -> Result<ExitCode, String> {
    let engine = engine()?;
    let project = current_project();
    let mut game = default_game();
    let mut out = project.join("docs").join("generated");
    let mut i = 0;
    while i < args.len() {
        let value = args.get(i + 1).cloned().ok_or(format!("{} requires a value", args[i]))?;
        match args[i].as_str() {
            "--game" => game = value,
            "--out" => out = PathBuf::from(value),
            other => return Err(format!("dump-api: unknown option '{other}'")),
        }
        i += 2;
    }
    let mut opts = LaunchOptions::new(&engine, resolve_game(&project, &game), &project);
    opts.log_dir = project.join("target").join("vf-dump-api-logs");
    let mut c = Client::launch(&opts).map_err(|e| e.to_string())?;
    // The name the game reports (not the path given), so the output is the same on every machine.
    let status = c.call("engine.status", json!({})).map_err(|e| e.to_string())?;
    let game = status["game"]["name"].as_str().unwrap_or("none").to_owned();
    let list = c.call("cmd.list", json!({})).map_err(|e| e.to_string())?;
    let mut commands = Vec::new();
    for item in list.as_array().cloned().unwrap_or_default() {
        let name = item["name"].as_str().unwrap_or_default();
        commands.push(c.call("cmd.describe", json!({ "name": name })).map_err(|e| e.to_string())?);
    }
    c.close();

    std::fs::create_dir_all(&out).map_err(|e| format!("{}: {e}", out.display()))?;
    let mut json_text = pretty(&json!({ "game": game, "commands": commands }));
    json_text.push('\n');
    std::fs::write(out.join("commands.json"), json_text).map_err(|e| e.to_string())?;
    std::fs::write(out.join("commands.md"), markdown(&game, &commands)).map_err(|e| e.to_string())?;
    eprintln!("wrote {} commands to {}", commands.len(), out.display());
    Ok(ExitCode::SUCCESS)
}

/// Escapes a table cell for Markdown.
fn cell(s: &str) -> String {
    s.replace('|', "\\|").replace('\n', " ")
}

fn type_of(schema: &Value) -> String {
    let mut s = match schema["type"].as_str().unwrap_or("any") {
        "array" => format!("array of {}", type_of(&schema["items"])),
        t => t.to_owned(),
    };
    if let Some(e) = schema["enum"].as_array() {
        s = e.iter().map(|v| v.to_string()).collect::<Vec<_>>().join(" / ");
    }
    match (schema.get("minimum"), schema.get("maximum")) {
        (Some(a), Some(b)) => s += &format!(" {a}..{b}"),
        (Some(a), None) => s += &format!(" ≥ {a}"),
        _ => {}
    }
    s
}

fn markdown(game: &str, commands: &[Value]) -> String {
    let text = |v: &Value| v.as_str().unwrap_or("").to_owned();
    let mut md = String::new();
    md.push_str("# Справочник команд (сгенерирован)\n\n");
    let source = if game == "none" {
        "только движок".to_owned()
    } else {
        format!("движок + игра `{game}`")
    };
    md.push_str(&format!(
        "> Создан `cargo xtask dump-api` из живого реестра: {source}. Не правьте вручную.\n\
         > Тот же список в машинном виде: `commands.json`. В работающем движке: `cmd.list`, `cmd.describe`.\n\n"
    ));
    md.push_str("| Команда | Вид | Владелец | Описание |\n|---|---|---|---|\n");
    for c in commands {
        let name = text(&c["name"]);
        md.push_str(&format!(
            "| [`{name}`](#{anchor}) | {} | {} | {} |\n",
            text(&c["kind"]),
            text(&c["owner"]),
            cell(&text(&c["doc"])),
            anchor = name.replace(['.', ':'], ""),
        ));
    }
    for c in commands {
        md.push_str(&format!("\n## `{}`\n\n{}\n\n", text(&c["name"]), text(&c["doc"])));
        let flags: Vec<String> =
            c["flags"].as_array().cloned().unwrap_or_default().iter().map(text).collect();
        md.push_str(&format!(
            "Вид: {} · владелец: {} · стоимость: {}{}\n\n",
            text(&c["kind"]),
            text(&c["owner"]),
            text(&c["cost"]),
            if flags.is_empty() { String::new() } else { format!(" · флаги: {}", flags.join(", ")) }
        ));
        let props = c["params"]["properties"].as_object().cloned().unwrap_or_default();
        if props.is_empty() {
            md.push_str("Без параметров.\n");
        } else {
            let required: Vec<String> =
                c["params"]["required"].as_array().cloned().unwrap_or_default().iter().map(text).collect();
            md.push_str("| Параметр | Тип | По умолчанию | Описание |\n|---|---|---|---|\n");
            for (p, s) in &props {
                let default = match s.get("default") {
                    Some(d) => format!("`{d}`"),
                    None if required.contains(p) => "**обязателен**".into(),
                    None => "—".into(),
                };
                md.push_str(&format!(
                    "| `{p}` | {} | {default} | {} |\n",
                    type_of(s),
                    cell(&text(&s["description"]))
                ));
            }
        }
        if let Some(ex) = c.get("example") {
            md.push_str(&format!("\nПример: `{ex}`\n"));
        }
    }
    md
}
