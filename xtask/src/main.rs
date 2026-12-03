//! `cargo xtask <command>` — the single entry point for development tasks (docs/rules/workflow.md).
//! Standard library only, so it builds instantly and needs no network.

use std::collections::BTreeSet;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, ExitCode, Stdio};
use std::thread::sleep;
use std::time::{Duration, SystemTime};

type R = Result<(), String>;

const HELP: &str = "\
usage: cargo xtask <command> [options] [-- <vfhost args>]

commands:
  build        build engine (CMake), host and all Rust crates
  run          build, then start the engine with the game
  watch        build, start the engine and rebuild the game on every source change (hot reload)
  test         build + cargo test + check-api + smoke/hot-reload/determinism + RPC + scenarios + docs
  check-api    compare vf_api.h layout (C compiler) with rust/vf-sys (sizes, offsets, constants)
  fmt          format Rust (rustfmt) and C++ (clang-format, if installed)
  lint         clippy with -D warnings
  scenario     build, then run scenario tests: cargo xtask scenario [file|dir ...] (default: scenarios/)
  dump-api     regenerate docs/generated/commands.md + .json from the live command registry

options:
  --config <debug|dev|release>   build configuration (default: dev)
  --game <name>                  game crate games/<name> (default: colony)
  --headless                     run without a window (run/watch)
";

#[derive(Clone, Copy, PartialEq, Eq)]
enum Config {
    Debug,
    Dev,
    Release,
}

impl Config {
    fn parse(s: &str) -> Option<Self> {
        match s {
            "debug" => Some(Self::Debug),
            "dev" => Some(Self::Dev),
            "release" => Some(Self::Release),
            _ => None,
        }
    }
    fn cmake_preset(self) -> &'static str {
        match self {
            Self::Debug => "debug",
            Self::Dev => "dev",
            Self::Release => "release",
        }
    }
    fn cmake_dir(self) -> &'static str {
        match self {
            Self::Debug => "Debug",
            Self::Dev => "RelWithDebInfo",
            Self::Release => "Release",
        }
    }
    fn cargo_dir(self) -> &'static str {
        if self == Self::Release { "release" } else { "debug" }
    }
}

#[derive(Clone)]
struct Opts {
    config: Config,
    game: String,
    headless: bool,
    passthrough: Vec<String>,
    positional: Vec<String>,
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    let Some(cmd) = args.first().cloned() else {
        print!("{HELP}");
        return ExitCode::from(2);
    };
    let opts = match parse_opts(&args[1..]) {
        Ok(o) => o,
        Err(e) => {
            eprintln!("xtask: {e}\n\n{HELP}");
            return ExitCode::from(2);
        }
    };
    let result = match cmd.as_str() {
        "build" => build(&opts),
        "run" => run(&opts),
        "watch" => watch(&opts),
        "test" => test(&opts),
        "check-api" => check_api(),
        "fmt" => fmt(),
        "lint" => lint(),
        "scenario" => scenario(&opts),
        "dump-api" => dump_api(&opts, None),
        "help" | "--help" | "-h" => {
            print!("{HELP}");
            Ok(())
        }
        other => Err(format!("unknown command '{other}' (see `cargo xtask help`)")),
    };
    match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("xtask: error: {e}");
            ExitCode::FAILURE
        }
    }
}

fn parse_opts(args: &[String]) -> Result<Opts, String> {
    let mut o = Opts {
        config: Config::Dev,
        game: "colony".into(),
        headless: false,
        passthrough: vec![],
        positional: vec![],
    };
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--config" => {
                i += 1;
                let v = args.get(i).ok_or("--config needs a value")?;
                o.config = Config::parse(v).ok_or_else(|| format!("unknown config '{v}'"))?;
            }
            "--game" => {
                i += 1;
                o.game = args.get(i).ok_or("--game needs a value")?.clone();
            }
            "--headless" => o.headless = true,
            "--" => {
                o.passthrough = args[i + 1..].to_vec();
                break;
            }
            other if !other.starts_with('-') => o.positional.push(other.to_owned()),
            other => return Err(format!("unknown option '{other}'")),
        }
        i += 1;
    }
    Ok(o)
}

// ------------------------------------------------------------------------------------------ paths

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).parent().expect("xtask lives in the repo root").to_path_buf()
}

fn host_exe(c: Config) -> PathBuf {
    root().join("build/vs/bin").join(c.cmake_dir()).join("vfhost.exe")
}

fn layout_dump_exe(c: Config) -> PathBuf {
    root().join("build/vs/bin").join(c.cmake_dir()).join("vf_api_layout_dump.exe")
}

fn game_dll(c: Config, game: &str) -> PathBuf {
    root().join("target").join(c.cargo_dir()).join(format!("game_{game}.dll"))
}

fn cargo() -> Command {
    let mut cmd = Command::new(env::var("CARGO").unwrap_or_else(|_| "cargo".into()));
    cmd.current_dir(root());
    cmd
}

fn step(name: &str) {
    println!("\n==> {name}");
}

fn exec(cmd: &mut Command, what: &str) -> R {
    let status = cmd.status().map_err(|e| format!("{what}: cannot start: {e}"))?;
    if status.success() { Ok(()) } else { Err(format!("{what} failed ({status})")) }
}

// ------------------------------------------------------------------------------------------ build

fn build_cpp(c: Config, target: Option<&str>) -> R {
    if !root().join("build/vs/CMakeCache.txt").exists() {
        step("cmake configure");
        exec(Command::new("cmake").current_dir(root()).args(["--preset", "vs"]), "cmake configure")?;
    }
    step(&format!("cmake build ({})", c.cmake_preset()));
    let mut cmd = Command::new("cmake");
    cmd.current_dir(root()).args(["--build", "--preset", c.cmake_preset()]);
    if let Some(t) = target {
        cmd.args(["--target", t]);
    }
    cmd.args(["--", "-m", "-v:minimal", "-nologo"]);
    exec(&mut cmd, "cmake build")
}

fn build_rust(c: Config, package: Option<&str>) -> R {
    step(&format!("cargo build ({})", package.unwrap_or("workspace")));
    let mut cmd = cargo();
    cmd.arg("build");
    match package {
        Some(p) => cmd.args(["-p", p]),
        None => cmd.args(["--workspace", "--exclude", "xtask"]), // xtask.exe is running: cannot relink
    };
    if c == Config::Release {
        cmd.arg("--release");
    }
    exec(&mut cmd, "cargo build")
}

fn build(o: &Opts) -> R {
    build_cpp(o.config, None)?;
    build_rust(o.config, None)
}

fn host_command(o: &Opts) -> Result<Command, String> {
    let dll = game_dll(o.config, &o.game);
    if !dll.exists() {
        return Err(format!("game module not found: {} (is there a games/{} crate?)", dll.display(), o.game));
    }
    let mut cmd = Command::new(host_exe(o.config));
    cmd.current_dir(root()).arg("--game").arg(dll);
    if o.headless {
        cmd.arg("--headless");
    }
    cmd.args(&o.passthrough);
    Ok(cmd)
}

fn run(o: &Opts) -> R {
    build(o)?;
    step("run");
    exec(&mut host_command(o)?, "vfhost")
}

// ------------------------------------------------------------------------------------------ watch

fn visit_files(dir: &Path, f: &mut dyn FnMut(&Path)) {
    let Ok(entries) = fs::read_dir(dir) else { return };
    for e in entries.flatten() {
        let p = e.path();
        if p.is_dir() {
            if p.file_name().is_some_and(|n| n == "target") {
                continue;
            }
            visit_files(&p, f);
        } else {
            f(&p);
        }
    }
}

fn newest_mtime(dirs: &[PathBuf]) -> SystemTime {
    let mut newest = SystemTime::UNIX_EPOCH;
    for d in dirs {
        visit_files(d, &mut |p| {
            if let Ok(t) = fs::metadata(p).and_then(|m| m.modified()) {
                newest = newest.max(t);
            }
        });
    }
    newest
}

fn watch(o: &Opts) -> R {
    build(o)?;
    let watched = [root().join("games").join(&o.game), root().join("rust")];
    step("watch");
    println!("engine runs with hot reload; editing Rust under games/{}/ or rust/ rebuilds the game.", o.game);
    println!("C++ changes need a restart (Ctrl+C, then `cargo xtask watch` again).");
    let mut child = host_command(o)?.spawn().map_err(|e| format!("cannot start vfhost: {e}"))?;
    let mut last = newest_mtime(&watched);
    loop {
        if let Some(status) = child.try_wait().map_err(|e| e.to_string())? {
            return if status.success() { Ok(()) } else { Err(format!("vfhost exited ({status})")) };
        }
        sleep(Duration::from_millis(300));
        let now = newest_mtime(&watched);
        if now != last {
            last = now;
            println!("\n[xtask watch] change detected, rebuilding game_{}", o.game);
            if let Err(e) = build_rust(o.config, Some(&format!("game_{}", o.game))) {
                println!("[xtask watch] build failed, engine keeps running the previous version: {e}");
            }
        }
    }
}

// ------------------------------------------------------------------------------------------ check-api

fn check_api() -> R {
    build_cpp(Config::Dev, Some("vf_api_layout_dump"))?;
    step("check-api: vf_api.h (C) vs rust/vf-sys");
    let out = Command::new(layout_dump_exe(Config::Dev))
        .output()
        .map_err(|e| format!("cannot run vf_api_layout_dump: {e}"))?;
    if !out.status.success() {
        return Err("vf_api_layout_dump failed".into());
    }
    let c_side: BTreeSet<String> =
        String::from_utf8_lossy(&out.stdout).lines().map(|l| l.trim().to_owned()).collect();
    let rust_side: BTreeSet<String> = vf_sys::layout::dump().lines().map(str::to_owned).collect();

    let only_c: Vec<_> = c_side.difference(&rust_side).collect();
    let only_rust: Vec<_> = rust_side.difference(&c_side).collect();
    if only_c.is_empty() && only_rust.is_empty() {
        let structs = c_side.iter().filter(|l| l.starts_with("S ")).count();
        let fields = c_side.iter().filter(|l| l.starts_with("F ")).count();
        let consts = c_side.iter().filter(|l| l.starts_with("K ")).count();
        println!("OK: {structs} structs, {fields} fields, {consts} constants match");
        return Ok(());
    }
    for l in &only_c {
        println!("  C only / differs:    {l}");
    }
    for l in &only_rust {
        println!("  Rust only / differs: {l}");
    }
    Err("rust/vf-sys does not match engine/include/vf/vf_api.h (see docs/rules/ffi.md)".into())
}

// ------------------------------------------------------------------------------------------ test

fn read_log(dir: &Path) -> Result<String, String> {
    fs::read_to_string(dir.join("latest.jsonl")).map_err(|e| format!("cannot read {}: {e}", dir.display()))
}

/// The `msg` values of heartbeat records (other fields such as time and thread id vary per run).
fn heartbeat_lines(log: &str) -> Vec<&str> {
    log.lines()
        .filter_map(|l| l.split_once("\"msg\":\"")?.1.split_once("\",\"file\"").map(|(msg, _)| msg))
        .filter(|msg| msg.starts_with("heartbeat"))
        .collect()
}

fn run_headless(o: &Opts, log_dir: &Path, extra: &[&str]) -> Result<String, String> {
    let _ = fs::remove_dir_all(log_dir);
    let mut cmd = host_command(o)?;
    cmd.args(["--headless", "--fast", "--rpc", "off", "--log-dir"])
        .arg(log_dir)
        .args(extra)
        .stdout(Stdio::null());
    exec(&mut cmd, "vfhost headless run")?;
    read_log(log_dir)
}

fn test(o: &Opts) -> R {
    build(o)?;

    step("cargo test");
    exec(cargo().args(["test", "--workspace", "--exclude", "xtask"]), "cargo test")?;

    check_api()?;

    step("smoke test: load game, run 125 ticks, force a hot reload every 40 ticks");
    let logs = root().join("build/test-logs");
    let log1 = run_headless(o, &logs.join("run1"), &["--max-ticks", "125", "--force-reload-every", "40"])?;
    let checks: [(&str, bool); 5] = [
        ("game loaded", log1.contains("loaded game '")),
        ("game init ran", log1.contains("reload=false")),
        ("3 hot reloads", log1.matches("reloaded (#").count() == 3 && log1.contains("reload=true")),
        ("systems tick after reload", heartbeat_lines(&log1).len() == 4),
        ("no errors logged", !log1.contains("\"level\":\"error\"")),
    ];
    let mut failed = false;
    for (name, ok) in checks {
        println!("  [{}] {name}", if ok { "ok" } else { "FAIL" });
        failed |= !ok;
    }
    if failed {
        return Err(format!("smoke test failed, see {}", logs.join("run1/latest.jsonl").display()));
    }

    step("determinism: same seed and inputs => identical results");
    let log2 = run_headless(o, &logs.join("run2"), &["--max-ticks", "125", "--force-reload-every", "40"])?;
    if heartbeat_lines(&log1) != heartbeat_lines(&log2) {
        return Err("two identical runs produced different results".into());
    }
    println!("  [ok] identical heartbeat output in two runs");

    rpc_smoke(o)?;
    run_scenarios(&Opts { positional: vec![], ..o.clone() })?;
    step("generated docs");
    check_generated_docs(o)?;

    println!("\nall tests passed");
    Ok(())
}

// ------------------------------------------------------------------------------------------ scenarios / RPC

fn vfctl_exe(c: Config) -> PathBuf {
    root().join("target").join(c.cargo_dir()).join("vfctl.exe")
}

fn scenario(o: &Opts) -> R {
    build(o)?;
    run_scenarios(o)
}

fn run_scenarios(o: &Opts) -> R {
    step("scenarios");
    let mut cmd = Command::new(vfctl_exe(o.config));
    cmd.current_dir(root()).arg("scenario").args(&o.positional).stdout(Stdio::null()); // summary on stderr
    exec(&mut cmd, "scenarios")
}

/// Writes docs/generated/commands.{md,json} (or into `out_dir`).
fn dump_api(o: &Opts, out_dir: Option<&Path>) -> R {
    if out_dir.is_none() {
        build(o)?;
    }
    let out = out_dir.map(Path::to_path_buf).unwrap_or_else(|| root().join("docs/generated"));
    step(&format!("dump-api -> {}", out.display()));
    let mut cmd = Command::new(vfctl_exe(o.config));
    cmd.current_dir(root()).args(["dump-api", "--game", &o.game, "--out"]).arg(&out);
    exec(&mut cmd, "vfctl dump-api")
}

/// The generated command reference must match the code (docs never lag behind).
fn check_generated_docs(o: &Opts) -> R {
    let tmp = root().join("build/test-logs/generated");
    dump_api(o, Some(&tmp))?;
    for f in ["commands.json", "commands.md"] {
        let fresh = fs::read_to_string(tmp.join(f)).map_err(|e| e.to_string())?;
        let committed = fs::read_to_string(root().join("docs/generated").join(f)).unwrap_or_default();
        if fresh.replace("\r\n", "\n") != committed.replace("\r\n", "\n") {
            return Err(format!("docs/generated/{f} is out of date: run `cargo xtask dump-api`"));
        }
    }
    println!("  [ok] docs/generated matches the command registry");
    Ok(())
}

/// TCP transport + token auth: start an engine with --rpc 0 and drive it with vfctl.
fn rpc_smoke(o: &Opts) -> R {
    step("RPC over TCP: vfctl status / call / shutdown");
    let dir = root().join("build/test-logs/rpc-tcp");
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let rpc_file = dir.join("rpc.json");
    let mut host = host_command(o)?;
    host.args(["--headless", "--paused", "--rpc", "0", "--rpc-file"])
        .arg(&rpc_file)
        .arg("--log-dir")
        .arg(&dir)
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    let mut child = host.spawn().map_err(|e| format!("cannot start vfhost: {e}"))?;
    let result = (|| -> R {
        for _ in 0..100 {
            if rpc_file.exists() {
                break;
            }
            sleep(Duration::from_millis(50));
        }
        let vfctl = |args: &[&str]| -> Result<String, String> {
            let out = Command::new(vfctl_exe(o.config))
                .current_dir(root())
                .arg("--rpc-file")
                .arg(&rpc_file)
                .args(args)
                .output()
                .map_err(|e| e.to_string())?;
            if !out.status.success() {
                return Err(format!("vfctl {args:?} failed: {}", String::from_utf8_lossy(&out.stderr)));
            }
            Ok(String::from_utf8_lossy(&out.stdout).into_owned())
        };
        let status = vfctl(&["status"])?;
        let step_out = vfctl(&["step", "30"])?;
        let say = vfctl(&["call", "colony.say", r#"{"text":"over tcp"}"#])?;
        let checks = [
            ("status names the game", status.contains("\"colony\"")),
            ("step reached tick 30", step_out.contains("\"tick\": 30")),
            ("game command over TCP", say.contains("\"said\": 1")),
        ];
        let mut failed = false;
        for (name, ok) in checks {
            println!("  [{}] {name}", if ok { "ok" } else { "FAIL" });
            failed |= !ok;
        }
        vfctl(&["shutdown"])?;
        if failed { Err("RPC smoke test failed".into()) } else { Ok(()) }
    })();
    for _ in 0..100 {
        if child.try_wait().ok().flatten().is_some() {
            return result;
        }
        sleep(Duration::from_millis(50));
    }
    let _ = child.kill();
    result.and(Err("engine did not exit after engine.shutdown".into()))
}

// ------------------------------------------------------------------------------------------ fmt / lint

fn find_clang_format() -> Option<PathBuf> {
    let exe = "clang-format.exe";
    let mut candidates: Vec<PathBuf> =
        env::var_os("PATH").map(|p| env::split_paths(&p).map(|d| d.join(exe)).collect()).unwrap_or_default();
    for vs in ["C:/Program Files/Microsoft Visual Studio/18", "C:/Program Files/Microsoft Visual Studio/2022"]
    {
        for edition in ["Insiders", "Community", "Professional", "Enterprise", "Preview"] {
            candidates.push(Path::new(vs).join(edition).join("VC/Tools/Llvm/x64/bin").join(exe));
        }
    }
    candidates.into_iter().find(|p| p.exists())
}

fn fmt() -> R {
    step("rustfmt");
    exec(cargo().args(["fmt", "--all"]), "cargo fmt")?;
    step("clang-format");
    let Some(clang_format) = find_clang_format() else {
        println!("clang-format not found: C++ left unformatted (install LLVM, e.g. `scoop install llvm`)");
        return Ok(());
    };
    let mut files = vec![];
    for dir in ["engine", "host"] {
        visit_files(&root().join(dir), &mut |p| {
            if matches!(p.extension().and_then(|e| e.to_str()), Some("h" | "cpp" | "c")) {
                files.push(p.to_path_buf());
            }
        });
    }
    exec(Command::new(clang_format).arg("-i").args(&files), "clang-format")
}

fn lint() -> R {
    step("clippy");
    exec(cargo().args(["clippy", "--workspace", "--all-targets", "--", "-D", "warnings"]), "cargo clippy")
}
