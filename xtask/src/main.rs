//! `cargo xtask <command>` — the single entry point for development tasks (docs/rules/workflow.md).
//! Standard library only, so it builds instantly and needs no network.
//!
//! The engine and each game live in separate repositories (ADR-020). This xtask builds and tests
//! the engine; a game is attached with `--game-dir` (or `VF_GAME_DIR`). A game repository's own
//! `cargo xtask` forwards here with `--game-dir <its root>`.

mod layers;
mod package;

use std::collections::BTreeSet;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, ExitCode, Stdio};
use std::thread::sleep;
use std::time::{Duration, SystemTime};

type R = Result<(), String>;

/// Game checkout used by default when it exists next to the engine (the owner's first game).
/// Override with `--game-dir` / `VF_GAME_DIR`, disable with `--no-game`.
const DEFAULT_GAME_DIR: &str = "../VoxColony";

const HELP: &str = "\
usage: cargo xtask <command> [options] [-- <vfhost args>]

commands:
  build        build the engine (CMake + Rust workspace) and the attached game
  run          build, then start the engine with the game
  launcher     window with buttons for the game, the editor, the plan, tests: what the project lists in
               launcher.vflaunch.toml (of the game; with --no-game of the engine)
  watch        build, start the engine and rebuild the game on every source change (hot reload)
  test         engine checks (cargo test, check-api, engine scenarios, docs/generated) and checks
               with the game (smoke/hot reload/determinism, RPC over TCP, game scenarios)
  check-layers #include of engine/src against the layers of docs/architecture/01-overview.md
  check-api    compare vf_api.h layout (C compiler) with rust/vf-sys (sizes, offsets, constants)
  bench        benchmark stand (engine/bench): budgets and regressions vs bench/baseline.json;
               cargo xtask bench -- --update-baseline | --filter <s> | --ticks N | --threads N
  fmt          format Rust (rustfmt) and C++ (clang-format, if installed)
  lint         clippy with -D warnings
  scenario     build, then run scenario tests: cargo xtask scenario [file|dir ...]
               (default: scenarios/ of the engine and of the game)
  dump-api     regenerate docs/generated/commands.{md,json} from the live command registry
  package      release build of the game as a folder and a .zip for players: target/package/ (title and
               start arguments: vfpackage.toml of the game), then a trial run of a copy elsewhere

options:
  --config <debug|dev|release>   build configuration (default: dev)
  --game-dir <path>              game repository (default: $VF_GAME_DIR, else ../VoxColony if present)
  --no-game                      engine only: no game is built, run or tested
  --game-only                    test/scenario/dump-api: only the game's part (used by game repos)
  --copy                         run: from a copy of vfhost, so that the engine can be rebuilt meanwhile
  --headless                     run without a window (run/watch)
  --perf                         scenario: fail on [perf] tick-time limits (test does it on the 4-thread run)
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
    /// Root of the attached game repository.
    game_dir: Option<PathBuf>,
    no_game: bool,
    game_only: bool,
    headless: bool,
    copy: bool,
    /// scenario: fail on [perf] tick-time limits.
    perf: bool,
    passthrough: Vec<String>,
    positional: Vec<String>,
}

impl Opts {
    fn game_dir(&self) -> Result<&Path, String> {
        self.game_dir.as_deref().ok_or_else(|| {
            "no game attached: pass --game-dir <path>, set VF_GAME_DIR, or use --no-game for engine-only checks"
                .to_owned()
        })
    }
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
    step_aside();
    let result = match cmd.as_str() {
        "build" => build(&opts),
        "run" => run(&opts),
        "launcher" => launcher(&opts),
        "watch" => watch(&opts),
        "test" => test(&opts),
        "check-api" => check_api(),
        "check-layers" => check_layers(),
        "bench" => bench(&opts),
        "fmt" => fmt(),
        "lint" => lint(),
        "scenario" => scenario(&opts),
        "dump-api" => dump_api(&opts, None),
        "package" => package::package(&opts),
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

/// Lets cargo replace this program while it runs. Windows does not delete or overwrite a running
/// executable, so `cargo xtask run` with an open window would stop every later build of xtask. A running
/// file may be renamed, though: it moves away and leaves a copy. Whatever fails here fails later in cargo.
fn step_aside() {
    if !cfg!(windows) {
        return;
    }
    let Ok(exe) = env::current_exe() else { return };
    let (Some(dir), Some(name)) = (exe.parent(), exe.file_name()) else { return };
    let away = dir.join("xtask-running");
    if fs::create_dir_all(&away).is_err() {
        return;
    }
    // Of those that have ended; the others cannot be deleted.
    for old in fs::read_dir(&away).into_iter().flatten().flatten() {
        let _ = fs::remove_file(old.path());
    }
    // Cargo links target/debug/xtask.exe to the one in deps/: both names are the same file.
    for (i, file) in [exe.clone(), dir.join("deps").join(name)].iter().enumerate() {
        let moved = away.join(format!("{}-{i}.exe", std::process::id()));
        if fs::rename(file, &moved).is_ok() && fs::copy(&moved, file).is_err() {
            let _ = fs::rename(&moved, file);
        }
    }
}

fn parse_opts(args: &[String]) -> Result<Opts, String> {
    let mut o = Opts {
        config: Config::Dev,
        game_dir: None,
        no_game: false,
        game_only: false,
        headless: false,
        copy: false,
        perf: false,
        passthrough: vec![],
        positional: vec![],
    };
    let mut explicit_game: Option<PathBuf> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--config" => {
                i += 1;
                let v = args.get(i).ok_or("--config needs a value")?;
                o.config = Config::parse(v).ok_or_else(|| format!("unknown config '{v}'"))?;
            }
            "--game-dir" => {
                i += 1;
                explicit_game = Some(PathBuf::from(args.get(i).ok_or("--game-dir needs a value")?));
            }
            "--no-game" => o.no_game = true,
            "--game-only" => o.game_only = true,
            "--headless" => o.headless = true,
            "--copy" => o.copy = true,
            "--perf" => o.perf = true,
            "--" => {
                o.passthrough = args[i + 1..].to_vec();
                break;
            }
            other if !other.starts_with('-') => o.positional.push(other.to_owned()),
            other => return Err(format!("unknown option '{other}'")),
        }
        i += 1;
    }
    if !o.no_game {
        o.game_dir = match explicit_game.or_else(|| env::var_os("VF_GAME_DIR").map(PathBuf::from)) {
            Some(d) => {
                let d = std::path::absolute(&d).map_err(|e| format!("{}: {e}", d.display()))?;
                if !d.join("Cargo.toml").is_file() {
                    return Err(format!("game dir {} has no Cargo.toml", d.display()));
                }
                Some(d)
            }
            None => {
                let d = root().join(DEFAULT_GAME_DIR);
                d.join("Cargo.toml").is_file().then(|| std::path::absolute(&d).unwrap_or(d))
            }
        };
    }
    if o.game_only && o.game_dir.is_none() {
        return Err("--game-only needs a game (--game-dir or VF_GAME_DIR)".into());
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

fn engine_tests_exe(c: Config) -> PathBuf {
    root().join("build/vs/bin").join(c.cmake_dir()).join("vf_engine_tests.exe")
}

fn layout_dump_exe(c: Config) -> PathBuf {
    root().join("build/vs/bin").join(c.cmake_dir()).join("vf_api_layout_dump.exe")
}

fn vfctl_exe(c: Config) -> PathBuf {
    root().join("target").join(c.cargo_dir()).join("vfctl.exe")
}

/// The single `game_*.dll` the game repository builds.
fn game_dll(c: Config, game_dir: &Path) -> Result<PathBuf, String> {
    let dir = game_dir.join("target").join(c.cargo_dir());
    let mut found: Vec<PathBuf> = fs::read_dir(&dir)
        .map_err(|e| format!("{}: {e} (build the game first)", dir.display()))?
        .flatten()
        .map(|e| e.path())
        .filter(|p| {
            p.extension().is_some_and(|x| x == "dll")
                && p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with("game_"))
        })
        .collect();
    found.sort();
    match found.len() {
        1 => Ok(found.remove(0)),
        0 => Err(format!("no game_*.dll in {} (does the game crate build a cdylib?)", dir.display())),
        _ => Err(format!("several game_*.dll in {}: {found:?}", dir.display())),
    }
}

fn cargo_in(dir: &Path) -> Command {
    let mut cmd = Command::new(env::var("CARGO").unwrap_or_else(|_| "cargo".into()));
    cmd.current_dir(dir);
    cmd
}

fn cargo() -> Command {
    cargo_in(&root())
}

fn step(name: &str) {
    println!("\n==> {name}");
}

fn exec(cmd: &mut Command, what: &str) -> R {
    let status = cmd.status().map_err(|e| format!("{what}: cannot start: {e}"))?;
    if status.success() { Ok(()) } else { Err(format!("{what} failed ({status})")) }
}

// ------------------------------------------------------------------------------------------ build

/// One build of the engine at a time: two of them write the same files and both fail (two cards of the
/// launcher, a test beside `run`). Free again when the file is closed, also after a crash.
fn build_lock() -> Result<fs::File, String> {
    let path = root().join("build/xtask.lock");
    let err = |e: std::io::Error| format!("{}: {e}", path.display());
    fs::create_dir_all(root().join("build")).map_err(err)?;
    let file = fs::OpenOptions::new()
        .create(true)
        .read(true)
        .write(true)
        .truncate(false)
        .open(&path)
        .map_err(err)?;
    if file.try_lock().is_err() {
        step("waiting: another build of the engine is running");
        file.lock().map_err(err)?;
    }
    Ok(file)
}

fn build_cpp(c: Config, target: Option<&str>) -> R {
    let _one_at_a_time = build_lock()?;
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

/// `cargo build` of a workspace (except its xtask, which may be the running executable).
fn build_workspace(c: Config, dir: &Path, what: &str) -> R {
    step(&format!("cargo build ({what})"));
    // An agent's session keeps vf-mcp running: a running program cannot be replaced, but renamed.
    let mcp = dir.join("target").join(c.cargo_dir()).join("vf-mcp.exe");
    for exe in [mcp.clone(), mcp.with_file_name("deps").join("vf_mcp.exe")] {
        if exe.is_file() && fs::OpenOptions::new().write(true).open(&exe).is_err() {
            let secs = SystemTime::now().duration_since(SystemTime::UNIX_EPOCH).map_or(0, |d| d.as_secs());
            let _ = fs::rename(&exe, exe.with_extension(format!("exe.old-session-{secs}")));
        }
    }
    let mut cmd = cargo_in(dir);
    cmd.args(["build", "--workspace", "--exclude", "xtask"]);
    if c == Config::Release {
        cmd.arg("--release");
    }
    exec(&mut cmd, "cargo build")
}

fn build(o: &Opts) -> R {
    build_cpp(o.config, None)?;
    build_workspace(o.config, &root(), "engine workspace")?;
    if let Some(g) = &o.game_dir {
        build_workspace(o.config, g, &format!("game {}", g.display()))?;
    }
    Ok(())
}

/// vfhost with the attached game (if any), running in the game's directory.
/// Content packs of the game: content/<pack>/pack.toml, by name.
fn content_packs(game: &Path) -> Vec<PathBuf> {
    let Ok(dirs) = fs::read_dir(game.join("content")) else { return Vec::new() };
    let mut packs: Vec<PathBuf> =
        dirs.flatten().map(|d| d.path()).filter(|p| p.join("pack.toml").is_file()).collect();
    packs.sort();
    packs
}

fn host_command(o: &Opts) -> Result<Command, String> {
    host_command_of(o, &host_exe(o.config))
}

fn host_command_of(o: &Opts, exe: &Path) -> Result<Command, String> {
    let mut cmd = Command::new(exe);
    match &o.game_dir {
        Some(g) => {
            cmd.current_dir(g).arg("--game").arg(game_dll(o.config, g)?);
            for pack in content_packs(g) {
                cmd.arg("--content").arg(pack);
            }
        }
        None => {
            cmd.current_dir(root());
        }
    }
    if o.headless {
        cmd.arg("--headless");
    }
    cmd.args(&o.passthrough);
    Ok(cmd)
}

fn run(o: &Opts) -> R {
    build(o)?;
    step("run");
    if !o.copy {
        return exec(&mut host_command(o)?, "vfhost");
    }
    // A slot whose files cannot be replaced belongs to a window that is still open.
    let exe = (0..16)
        .find_map(|n| copy_host(o.config, &format!("window-{n}")).ok())
        .ok_or("cannot copy vfhost to target/launcher")?;
    exec(&mut host_command_of(o, &exe)?, "vfhost")
}

/// A running program cannot be overwritten, so windows that stay open while the engine is being
/// rebuilt run from copies: target/launcher/<slot>/.
fn copy_host(c: Config, slot: &str) -> Result<PathBuf, String> {
    let from = host_exe(c);
    let dir = root().join("target/launcher").join(slot);
    fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    for name in ["vfhost.exe", "vfengine.dll"] {
        let to = dir.join(name);
        fs::copy(from.with_file_name(name), &to).map_err(|e| format!("{}: {e}", to.display()))?;
    }
    Ok(dir.join("vfhost.exe"))
}

/// Starts a program that inherits no handles and has no console. `Command` passes on every inheritable
/// handle whatever its stdio, so a window that outlives this command would keep the pipe of the caller
/// open: `cargo xtask launcher | tail` would never end.
#[cfg(windows)]
fn start_detached(exe: &Path, args: &[String], dir: &Path) -> R {
    use std::ffi::c_void;
    use std::os::windows::ffi::OsStrExt;
    #[repr(C)]
    struct StartupInfo {
        cb: u32,
        names: [*const u16; 3],
        sizes_and_flags: [u32; 8],
        show: u16,
        reserved_size: u16,
        pointers: [*const c_void; 4],
    }
    #[repr(C)]
    struct ProcessInfo {
        process: *mut c_void,
        thread: *mut c_void,
        ids: [u32; 2],
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn CreateProcessW(
            app: *const u16,
            line: *mut u16,
            process_security: *const c_void,
            thread_security: *const c_void,
            inherit: i32,
            flags: u32,
            env: *const c_void,
            dir: *const u16,
            startup: *const StartupInfo,
            info: *mut ProcessInfo,
        ) -> i32;
        fn WaitForSingleObject(handle: *mut c_void, ms: u32) -> u32;
        fn GetExitCodeProcess(handle: *mut c_void, code: *mut u32) -> i32;
        fn CloseHandle(handle: *mut c_void) -> i32;
    }
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    let wide = |s: &std::ffi::OsStr| s.encode_wide().chain([0]).collect::<Vec<u16>>();
    if args.iter().any(|a| a.contains('"') || a.ends_with('\\')) {
        return Err("launcher arguments cannot contain quotes or end with a backslash".into());
    }
    let mut line = format!("\"{}\"", exe.display());
    for a in args {
        line += &format!(" \"{a}\"");
    }
    let (app, mut line, dir) = (wide(exe.as_os_str()), wide(line.as_ref()), wide(dir.as_os_str()));
    let startup = StartupInfo {
        cb: size_of::<StartupInfo>() as u32,
        names: [std::ptr::null(); 3],
        sizes_and_flags: [0; 8],
        show: 0,
        reserved_size: 0,
        pointers: [std::ptr::null(); 4],
    };
    let mut info = ProcessInfo { process: std::ptr::null_mut(), thread: std::ptr::null_mut(), ids: [0; 2] };
    let null = std::ptr::null();
    // SAFETY: the strings end with 0 and outlive the call, both structures have the layout of
    // STARTUPINFOW and PROCESS_INFORMATION, and the two handles it returns are closed once.
    unsafe {
        if CreateProcessW(
            app.as_ptr(),
            line.as_mut_ptr(),
            null,
            null,
            0,
            CREATE_NO_WINDOW,
            null,
            dir.as_ptr(),
            &startup,
            &mut info,
        ) == 0
        {
            return Err(format!("cannot start {}: {}", exe.display(), std::io::Error::last_os_error()));
        }
        // A mistake in the file ends it at once; otherwise it goes on without this console.
        let mut code = 0;
        if WaitForSingleObject(info.process, 1500) == 0 {
            GetExitCodeProcess(info.process, &mut code);
        }
        CloseHandle(info.thread);
        CloseHandle(info.process);
        if code == 0 {
            Ok(())
        } else {
            Err(format!("the launcher ended with code {code}, see logs/launcher"))
        }
    }
}

#[cfg(not(windows))]
fn start_detached(exe: &Path, args: &[String], dir: &Path) -> R {
    Command::new(exe).args(args).current_dir(dir).spawn().map(|_| ()).map_err(|e| e.to_string())
}

/// Brings the launcher window with this title to the front; false: there is none.
#[cfg(windows)]
fn show_window(title: &str) -> bool {
    use std::ffi::c_void;
    #[link(name = "user32")]
    unsafe extern "system" {
        fn FindWindowW(class: *const u16, title: *const u16) -> *mut c_void;
        fn IsIconic(window: *mut c_void) -> i32;
        fn ShowWindow(window: *mut c_void, how: i32) -> i32;
        fn SetForegroundWindow(window: *mut c_void) -> i32;
    }
    const SW_RESTORE: i32 = 9;
    let wide = |s: &str| s.encode_utf16().chain([0]).collect::<Vec<u16>>();
    // The class of SDL windows: a folder of the same name open in Explorer is not the launcher.
    let (class, title) = (wide("SDL_app"), wide(title));
    // SAFETY: both strings end with 0 and outlive the calls; a window that is gone makes them fail.
    unsafe {
        let window = FindWindowW(class.as_ptr(), title.as_ptr());
        if window.is_null() {
            return false;
        }
        if IsIconic(window) != 0 {
            ShowWindow(window, SW_RESTORE);
        }
        SetForegroundWindow(window);
        true
    }
}

#[cfg(not(windows))]
fn show_window(_title: &str) -> bool {
    false
}

/// The window opens at once from the last build: its buttons build what they start. Only a checkout
/// that was never built waits, and one whose engine is too old for the file.
fn launcher(o: &Opts) -> R {
    let dir = o.game_dir.clone().unwrap_or_else(root);
    let file = dir.join("launcher.vflaunch.toml");
    if !file.is_file() {
        return Err(format!("{} not found", file.display()));
    }
    let mut fresh = false;
    if !host_exe(o.config).with_file_name("vfengine.dll").is_file() || !host_exe(o.config).is_file() {
        build_cpp(o.config, None)?;
        fresh = true;
    }
    let slot = if o.game_dir.is_some() { "game" } else { "engine" };
    let exe = match copy_host(o.config, slot) {
        Ok(exe) => exe,
        Err(e) => {
            let text = fs::read_to_string(&file).unwrap_or_default();
            let title = text.lines().find_map(|l| l.strip_prefix("title = \"")?.split('"').next());
            if title.is_some_and(show_window) {
                println!("the launcher is open already");
                return Ok(());
            }
            return Err(format!("is the launcher open already? {e}"));
        }
    };
    step("launcher");
    // Its own rpc file and logs: .vf/rpc.json and logs/latest.jsonl belong to what it starts.
    let mut args: Vec<String> =
        ["--rpc-file", ".vf/launcher.json", "--log-dir", "logs/launcher"].map(String::from).into();
    args.extend(["--launcher".into(), file.display().to_string()]);
    args.extend(o.passthrough.iter().cloned());
    let started = start_detached(&exe, &args, &dir);
    if started.is_ok() || fresh {
        return started;
    }
    build_cpp(o.config, None)?;
    copy_host(o.config, slot)?;
    start_detached(&exe, &args, &dir)
}

// ------------------------------------------------------------------------------------------ watch

fn visit_files(dir: &Path, f: &mut dyn FnMut(&Path)) {
    let Ok(entries) = fs::read_dir(dir) else { return };
    for e in entries.flatten() {
        let p = e.path();
        if p.is_dir() {
            if p.file_name().is_some_and(|n| n == "target" || n == "logs" || n == ".git" || n == ".vf") {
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
            if p.extension().is_some_and(|e| e == "rs" || e == "toml")
                && let Ok(t) = fs::metadata(p).and_then(|m| m.modified())
            {
                newest = newest.max(t);
            }
        });
    }
    newest
}

fn watch(o: &Opts) -> R {
    build(o)?;
    let game = o.game_dir()?.to_path_buf();
    let watched = [game.clone(), root().join("rust")];
    step("watch");
    println!(
        "engine runs with hot reload; editing Rust in {} or rust/vf* rebuilds the game.",
        game.display()
    );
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
            println!("\n[xtask watch] change detected, rebuilding the game");
            if let Err(e) = build_workspace(o.config, &game, "game") {
                println!("[xtask watch] build failed, engine keeps running the previous version: {e}");
            }
        }
    }
}

// ------------------------------------------------------------------------------------------ native tests

fn native_tests() -> R {
    build_cpp(Config::Dev, Some("vf_engine_tests"))?;
    step("native engine tests (vf_engine_tests)");
    exec(Command::new(engine_tests_exe(Config::Dev)).current_dir(root()), "vf_engine_tests")
}

// ------------------------------------------------------------------------------------------ bench

/// Builds and runs the benchmark stand (engine/bench). The report goes to target/bench/latest.json
/// and is compared with bench/baseline.json: a case over its budget or more than 10% slower than
/// the baseline fails. `cargo xtask bench -- --update-baseline` rewrites the baseline; other
/// vf_bench options (--filter, --ticks, --threads) pass through after `--` too.
fn bench(o: &Opts) -> R {
    let c = if o.config == Config::Debug { Config::Dev } else { o.config };
    build_cpp(c, Some("vf_bench"))?;
    step("benchmarks (vf_bench)");
    let out_dir = root().join("target/bench");
    fs::create_dir_all(&out_dir).map_err(|e| e.to_string())?;
    let exe = root().join("build/vs/bin").join(c.cmake_dir()).join("vf_bench.exe");
    exec(
        Command::new(exe)
            .current_dir(root())
            .arg("--out")
            .arg(out_dir.join("latest.json"))
            .arg("--baseline")
            .arg(root().join("bench/baseline.json"))
            .args(&o.passthrough),
        "vf_bench",
    )
}
// ------------------------------------------------------------------------------------------ check-layers

fn check_layers() -> R {
    step("check-layers: #include of engine/src");
    layers::check(&root().join("engine/src"))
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

fn json_str<'a>(line: &'a str, key: &str) -> Option<&'a str> {
    let pat = format!("\"{key}\":\"");
    let start = line.find(&pat)? + pat.len();
    let rest = &line[start..];
    let mut end = 0;
    let bytes = rest.as_bytes();
    while end < bytes.len() {
        match bytes[end] {
            b'\\' => end += 2,
            b'"' => return Some(&rest[..end]),
            _ => end += 1,
        }
    }
    None
}

fn json_u64(line: &str, key: &str) -> Option<u64> {
    let pat = format!("\"{key}\":");
    let start = line.find(&pat)? + pat.len();
    let digits: String = line[start..].chars().take_while(char::is_ascii_digit).collect();
    digits.parse().ok()
}

/// `(tick, msg)` of every record logged by game code (module `game_*`). Time, thread ids and
/// file paths vary per run; these must not.
fn game_records(log: &str) -> Vec<(u64, String)> {
    log.lines()
        .filter(|l| json_str(l, "module").is_some_and(|m| m.starts_with("game_")))
        .map(|l| (json_u64(l, "tick").unwrap_or(0), json_str(l, "msg").unwrap_or("").to_owned()))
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

fn report(checks: &[(&str, bool)]) -> bool {
    let mut ok = true;
    for (name, pass) in checks {
        println!("  [{}] {name}", if *pass { "ok" } else { "FAIL" });
        ok &= *pass;
    }
    ok
}

fn test(o: &Opts) -> R {
    build(o)?;
    if !o.game_only {
        step("cargo test (engine)");
        exec(cargo().args(["test", "--workspace", "--exclude", "xtask"]), "cargo test")?;
        native_tests()?;
        check_api()?;
        check_layers()?;
        crash_test(o)?;
        run_scenarios(o, &[root().join("scenarios")])?;
        step("generated docs (engine)");
        check_generated_docs(o)?;
    }
    if o.no_game {
        println!("\nengine tests passed (--no-game: checks that need a game were skipped)");
        return Ok(());
    }
    let game = o.game_dir()?.to_path_buf();
    println!("\n==> checks with the game {}", game.display());

    step("cargo test (game)");
    exec(cargo_in(&game).args(["test", "--workspace", "--exclude", "xtask"]), "cargo test (game)")?;

    step("smoke test: load the game, run 125 ticks, force a hot reload every 40 ticks");
    let logs = game.join("target/vf-test-logs");
    let reload_args = ["--max-ticks", "125", "--force-reload-every", "40"];
    let log1 = run_headless(o, &logs.join("run1"), &reload_args)?;
    let records = game_records(&log1);
    let ok = report(&[
        ("game loaded", log1.contains("loaded game '")),
        ("game code logged at init", records.iter().any(|(t, _)| *t == 0)),
        ("3 hot reloads", log1.matches("reloaded (#").count() == 3),
        ("game systems run between reloads", records.iter().any(|(t, _)| *t > 40 && t % 40 != 0)),
        ("no errors logged", !log1.contains("\"level\":\"error\"")),
    ]);
    if !ok {
        return Err(format!("smoke test failed, see {}", logs.join("run1/latest.jsonl").display()));
    }

    step("determinism: same seed and inputs => identical game output");
    let log2 = run_headless(o, &logs.join("run2"), &reload_args)?;
    if records != game_records(&log2) {
        return Err("two identical runs produced different game output".into());
    }
    println!("  [ok] identical game log output in two runs ({} records)", records.len());

    rpc_smoke(o)?;
    scenarios_threads_determinism(o, &game.join("scenarios"))?;
    if game.join("docs/generated").is_dir() {
        step("generated docs (game)");
        check_generated_docs(&Opts { game_only: true, ..o.clone() })?;
    }
    println!("\nall tests passed");
    Ok(())
}

/// A crash leaves a report, and its journal plays up to the tick of the crash.
fn crash_test(o: &Opts) -> R {
    step("crash report");
    let logs = root().join("target/vf-crash-test");
    let _ = fs::remove_dir_all(&logs); // of the last test
    let status = Command::new(host_exe(o.config))
        .current_dir(root())
        .args(["--headless", "--fast", "--rpc", "off", "--crash-at", "50", "--max-ticks", "100"])
        .args(["--content", "engine/tests/content/core"])
        .args(["--start", r#"world.create_chunks {"box": [[0, 0, 0], [32, 32, 32]]}"#])
        .arg("--log-dir")
        .arg(&logs)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map_err(|e| format!("cannot start the engine: {e}"))?;
    let mut files = Vec::new();
    visit_files(&logs.join("crashes"), &mut |f| files.push(f.to_path_buf()));
    let of = |end: &str| files.iter().find(|f| f.to_string_lossy().ends_with(end));
    let text = of(".txt").and_then(|f| fs::read_to_string(f).ok()).unwrap_or_default();
    let mut replay = String::new();
    if let Some(journal) = of(".commands.jsonl") {
        let out = Command::new(vfctl_exe(o.config))
            .current_dir(root())
            .arg("replay")
            .arg(journal)
            .output()
            .map_err(|e| format!("cannot run vfctl: {e}"))?;
        replay = String::from_utf8_lossy(&out.stdout).into_owned();
    }
    let ok = report(&[
        ("the engine died", !status.success()),
        ("the report names the crash", text.starts_with("crash: access violation")),
        ("it knows the tick", text.contains("ticks run: 50\n")),
        ("the stack names the function", text.contains("crash_now")),
        ("a minidump", of(".dmp").and_then(|f| f.metadata().ok()).is_some_and(|m| m.len() > 10_000)),
        ("a copy of the log", of(".log.jsonl").is_some()),
        (
            "the journal plays up to the crash",
            replay.contains("\"ticks\": 50") && replay.contains("\"failed\": 0"),
        ),
    ]);
    if ok { Ok(()) } else { Err(format!("see {}", logs.display())) }
}

// ------------------------------------------------------------------------------------------ scenarios / RPC

fn scenario(o: &Opts) -> R {
    build(o)?;
    let inputs: Vec<PathBuf> = if !o.positional.is_empty() {
        // vfctl runs in the game directory: resolve relative paths against the caller's directory.
        o.positional.iter().map(|p| std::path::absolute(p).unwrap_or_else(|_| PathBuf::from(p))).collect()
    } else {
        let mut v = Vec::new();
        if !o.game_only {
            v.push(root().join("scenarios"));
        }
        if let Some(g) = &o.game_dir {
            v.push(g.join("scenarios"));
        }
        v
    };
    run_scenarios(o, &inputs)
}

fn run_scenarios(o: &Opts, inputs: &[PathBuf]) -> R {
    step("scenarios");
    let mut cmd = Command::new(vfctl_exe(o.config));
    cmd.current_dir(o.game_dir.as_deref().unwrap_or(&root()))
        .args(["scenario", "--replay"]) // each journal again: the same world.hash
        .args(if o.perf { &["--perf"][..] } else { &[][..] })
        .args(inputs)
        .stdout(Stdio::null()); // summary on stderr
    exec(&mut cmd, "scenarios")
}

/// Runs the scenarios in `dir` with 1 and with 4 threads: both runs must pass and every scenario
/// must end with the same `world.hash` (phase 2 exit criterion: determinism 1 vs N threads).
fn scenarios_threads_determinism(o: &Opts, dir: &Path) -> R {
    let run = |threads: u32| -> Result<Vec<(String, String)>, String> {
        step(&format!("scenarios ({threads} thread{})", if threads == 1 { "" } else { "s" }));
        let out = Command::new(vfctl_exe(o.config))
            .current_dir(o.game_dir.as_deref().unwrap_or(&root()))
            .args(["scenario", "--threads", &threads.to_string()])
            .args(if threads > 1 { &["--perf"][..] } else { &[][..] }) // [perf] limits: on the N-thread run
            .arg(dir)
            .stdout(Stdio::null())
            .output()
            .map_err(|e| format!("cannot run vfctl: {e}"))?;
        let stderr = String::from_utf8_lossy(&out.stderr);
        eprint!("{stderr}");
        if !out.status.success() {
            return Err(format!("scenarios failed with {threads} thread(s)"));
        }
        // "PASS <name> (<ms> ms, tick <n>, hash <hex>)"
        Ok(stderr
            .lines()
            .filter_map(|l| {
                let rest = l.strip_prefix("PASS ")?;
                let name = rest.split(' ').next()?.to_owned();
                let hash = rest.rsplit("hash ").next()?.trim_end_matches(')').to_owned();
                Some((name, hash))
            })
            .collect())
    };
    let one = run(1)?;
    let many = run(4)?;
    step("determinism: 1 thread vs 4 threads => identical world.hash per scenario");
    if one.is_empty() || one != many {
        let mut msg = String::from("world.hash differs between 1 and 4 threads:\n");
        for ((name, a), (_, b)) in one.iter().zip(many.iter()) {
            msg += &format!("  {name}: {a} vs {b}\n");
        }
        return Err(msg);
    }
    println!("  [ok] {} scenarios, identical world.hash with 1 and 4 threads", one.len());
    Ok(())
}

/// Writes `commands.{md,json}`: the engine's commands into the engine's docs/generated, or with
/// `--game-only` engine + game commands into the game's docs/generated (or into `out_dir`).
fn dump_api(o: &Opts, out_dir: Option<&Path>) -> R {
    if out_dir.is_none() {
        build(o)?;
    }
    let (game, project) = if o.game_only {
        let g = o.game_dir()?;
        (game_dll(o.config, g)?.display().to_string(), g.to_path_buf())
    } else {
        ("none".to_owned(), root())
    };
    let out = out_dir.map(Path::to_path_buf).unwrap_or_else(|| project.join("docs/generated"));
    step(&format!("dump-api -> {}", out.display()));
    let mut cmd = Command::new(vfctl_exe(o.config));
    cmd.current_dir(&project).args(["dump-api", "--game", &game, "--out"]).arg(&out);
    exec(&mut cmd, "vfctl dump-api")
}

/// The generated command reference must match the code (docs never lag behind).
fn check_generated_docs(o: &Opts) -> R {
    let project = if o.game_only { o.game_dir()?.to_path_buf() } else { root() };
    let tmp = project.join("target/vf-test-logs/generated");
    dump_api(o, Some(&tmp))?;
    for f in ["commands.json", "commands.md"] {
        let fresh = fs::read_to_string(tmp.join(f)).map_err(|e| e.to_string())?;
        let committed = fs::read_to_string(project.join("docs/generated").join(f)).unwrap_or_default();
        if fresh.replace("\r\n", "\n") != committed.replace("\r\n", "\n") {
            return Err(format!(
                "{} is out of date: run `cargo xtask dump-api`",
                project.join("docs/generated").join(f).display()
            ));
        }
    }
    println!("  [ok] docs/generated matches the command registry");
    Ok(())
}

/// TCP transport + token auth: start an engine with the game and --rpc 0, drive it with vfctl.
fn rpc_smoke(o: &Opts) -> R {
    step("RPC over TCP: vfctl status / step / cmd.list / shutdown");
    let dir = o.game_dir()?.join("target/vf-test-logs/rpc-tcp");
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
        let list = vfctl(&["call", "cmd.list", r#"{"full":true}"#])?;
        let ok = report(&[
            ("status reports a loaded game", status.contains("\"game\": {")),
            ("step reached tick 30", step_out.contains("\"tick\": 30")),
            ("game commands registered", list.contains("\"owner\": \"game\"")),
        ]);
        vfctl(&["shutdown"])?;
        if ok { Ok(()) } else { Err(format!("RPC smoke test failed:\n{status}")) }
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
