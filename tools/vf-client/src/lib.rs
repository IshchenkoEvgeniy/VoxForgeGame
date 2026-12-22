//! Client for the VoxForge control protocol (JSON-RPC 2.0, one message per line) and the
//! scenario runner. Shared by `vfctl` and `vf-mcp` — docs/architecture/09-ai-integration.md.
//!
//! Two ways to reach an engine:
//! - [`Client::launch`] starts `vfhost` as a child process speaking RPC over its stdin/stdout.
//!   The engine exits when the client goes away (stdin closes), so nothing is left running.
//! - [`Client::attach`] connects over TCP to an engine started elsewhere, using the port and
//!   token from `.vf/rpc.json`.

pub mod scenario;

use serde_json::{Value, json};
use std::fmt;
use std::io::{BufRead, BufReader, Write};
use std::net::TcpStream;
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::{Receiver, RecvTimeoutError, channel};
use std::time::Duration;

pub const DEFAULT_TIMEOUT: Duration = Duration::from_secs(120);

/// A failed call: JSON-RPC error, transport failure, or timeout.
#[derive(Debug, Clone)]
pub struct RpcError {
    pub code: i64,
    pub message: String,
    /// `VF_ERR_*` name when the engine reported one.
    pub vf_error: Option<String>,
}

impl RpcError {
    pub fn transport(message: impl Into<String>) -> Self {
        Self { code: -32099, message: message.into(), vf_error: None }
    }
}

impl fmt::Display for RpcError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match &self.vf_error {
            Some(e) => write!(f, "{} ({e})", self.message),
            None => write!(f, "{}", self.message),
        }
    }
}

impl std::error::Error for RpcError {}

pub type Result<T> = std::result::Result<T, RpcError>;

enum Transport {
    Child { child: Child, stdin: Option<ChildStdin> },
    Tcp { stream: TcpStream },
}

/// A connection to one engine instance.
pub struct Client {
    transport: Transport,
    lines: Receiver<String>,
    next_id: u64,
    pub timeout: Duration,
    /// Directory with latest.jsonl / commands.jsonl of this engine, when known.
    pub log_dir: Option<PathBuf>,
}

/// How to start an engine with [`Client::launch`].
#[derive(Clone, Debug)]
pub struct LaunchOptions {
    pub host: PathBuf,
    pub game: Option<PathBuf>,
    pub log_dir: PathBuf,
    pub paused: bool,
    pub seed: Option<u64>,
    pub extra_args: Vec<String>,
    /// Pass engine console output (stderr) through to ours. Off: logs only go to files.
    pub inherit_stderr: bool,
    /// Working directory of the engine (relative file paths in commands resolve against it).
    /// None: the caller's.
    pub cwd: Option<PathBuf>,
}

impl LaunchOptions {
    /// Dev build of `vfhost` from `engine_root`, logs in `<project>/logs`.
    pub fn new(engine_root: &Path, game: Option<PathBuf>, project: &Path) -> Self {
        Self {
            host: host_path(engine_root, "dev"),
            game,
            log_dir: project.join("logs"),
            paused: true,
            seed: None,
            extra_args: Vec::new(),
            inherit_stderr: false,
            cwd: None,
        }
    }
}

// ------------------------------------------------------------------------------------------ paths
//
// The engine and each game live in separate repositories (ADR-020). Two roots matter:
// - the **engine root** (VoxForgeGame checkout): where vfhost and these tools are built;
// - the **project**: the repository being worked on (a game, or the engine itself), which owns
//   the game dll, scenarios, logs and `.vf/rpc.json`.

/// `build/vs/bin/<Config>/vfhost.exe` for `dev` | `debug` | `release`.
pub fn host_path(engine_root: &Path, config: &str) -> PathBuf {
    let cfg = match config {
        "debug" => "Debug",
        "release" => "Release",
        _ => "RelWithDebInfo",
    };
    engine_root.join("build").join("vs").join("bin").join(cfg).join("vfhost.exe")
}

/// The engine checkout: `$VF_ENGINE_DIR`, else the ancestor of this executable (tools are built
/// inside the engine repository), else of the current directory, that contains `vf_api.h`.
pub fn engine_root() -> Option<PathBuf> {
    if let Ok(dir) = std::env::var("VF_ENGINE_DIR") {
        return Some(PathBuf::from(dir));
    }
    let is_engine = |p: &Path| p.join("engine").join("include").join("vf").join("vf_api.h").is_file();
    let from_exe = std::env::current_exe()
        .ok()
        .and_then(|e| e.ancestors().find(|p| is_engine(p)).map(Path::to_path_buf));
    from_exe.or_else(|| {
        let cwd = std::env::current_dir().ok()?;
        cwd.ancestors().find(|p| is_engine(p)).map(Path::to_path_buf)
    })
}

/// The project containing `start`: the nearest ancestor with a Cargo workspace manifest
/// (`[workspace]` in Cargo.toml). Falls back to `start` itself.
pub fn project_root(start: &Path) -> PathBuf {
    let start = std::path::absolute(start).unwrap_or_else(|_| start.to_path_buf());
    for dir in start.ancestors() {
        let manifest = dir.join("Cargo.toml");
        if std::fs::read_to_string(&manifest).is_ok_and(|t| t.lines().any(|l| l.trim() == "[workspace]")) {
            return dir.to_path_buf();
        }
    }
    start
}

/// The project of the current directory.
pub fn current_project() -> PathBuf {
    project_root(&std::env::current_dir().unwrap_or_else(|_| PathBuf::from(".")))
}

/// The game to use when none is given: `$VF_GAME` (set by the game repository's `.mcp.json`),
/// else no game.
pub fn default_game() -> String {
    std::env::var("VF_GAME").unwrap_or_else(|_| "none".to_owned())
}

/// Resolves a game reference relative to `project`:
/// `"none"`/`""` → no game; a name (`mygame`) → `<project>/target/debug/game_mygame.dll`;
/// anything that looks like a path → that path (relative to the project).
pub fn resolve_game(project: &Path, game: &str) -> Option<PathBuf> {
    if game.is_empty() || game == "none" {
        return None;
    }
    if game.ends_with(".dll") || game.contains('/') || game.contains('\\') {
        let p = PathBuf::from(game);
        return Some(if p.is_absolute() { p } else { project.join(p) });
    }
    Some(project.join("target").join("debug").join(format!("game_{game}.dll")))
}

fn spawn_line_reader<R: std::io::Read + Send + 'static>(reader: R) -> Receiver<String> {
    let (tx, rx) = channel();
    std::thread::spawn(move || {
        for line in BufReader::new(reader).lines() {
            let Ok(line) = line else { break };
            if tx.send(line).is_err() {
                break;
            }
        }
    });
    rx
}

impl Client {
    /// Starts `vfhost --headless --rpc stdio` and connects to it.
    pub fn launch(opts: &LaunchOptions) -> Result<Client> {
        if !opts.host.is_file() {
            return Err(RpcError::transport(format!(
                "engine not found at {} (build the engine: `cargo xtask build` in the VoxForgeGame repo)",
                opts.host.display()
            )));
        }
        let mut cmd = Command::new(&opts.host);
        cmd.arg("--headless").arg("--rpc").arg("stdio").arg("--log-dir").arg(&opts.log_dir);
        if let Some(game) = &opts.game {
            if !game.is_file() {
                return Err(RpcError::transport(format!(
                    "game module not found at {} (build the game: `cargo xtask build` in its repo)",
                    game.display()
                )));
            }
            cmd.arg("--game").arg(game);
        }
        if opts.paused {
            cmd.arg("--paused");
        }
        if let Some(seed) = opts.seed {
            cmd.arg("--seed").arg(seed.to_string());
        }
        cmd.args(&opts.extra_args);
        if let Some(dir) = &opts.cwd {
            cmd.current_dir(dir);
        }
        cmd.stdin(Stdio::piped()).stdout(Stdio::piped());
        cmd.stderr(if opts.inherit_stderr { Stdio::inherit() } else { Stdio::null() });
        let mut child = cmd.spawn().map_err(|e| RpcError::transport(format!("cannot start engine: {e}")))?;
        let stdout = child.stdout.take().expect("piped stdout");
        let stdin = child.stdin.take();
        let mut client = Client {
            transport: Transport::Child { child, stdin },
            lines: spawn_line_reader(stdout),
            next_id: 1,
            timeout: DEFAULT_TIMEOUT,
            log_dir: Some(opts.log_dir.clone()),
        };
        // First call doubles as the readiness check (the game is loaded before RPC starts).
        client.call("engine.status", json!({})).map_err(|e| {
            RpcError::transport(format!(
                "engine did not answer ({e}); see {}",
                opts.log_dir.join("latest.jsonl").display()
            ))
        })?;
        Ok(client)
    }

    /// Connects to an engine that wrote `rpc_file` (default `.vf/rpc.json`).
    pub fn attach(rpc_file: &Path) -> Result<Client> {
        let text = std::fs::read_to_string(rpc_file).map_err(|e| {
            RpcError::transport(format!(
                "cannot read {} ({e}): is an engine running with --rpc? (start one: vfctl launch)",
                rpc_file.display()
            ))
        })?;
        let info: Value = serde_json::from_str(&text)
            .map_err(|e| RpcError::transport(format!("{} is not valid JSON: {e}", rpc_file.display())))?;
        let port = info["port"].as_u64().ok_or_else(|| RpcError::transport("rpc file has no port"))?;
        let token = info["token"].as_str().ok_or_else(|| RpcError::transport("rpc file has no token"))?;
        let stream = TcpStream::connect(("127.0.0.1", port as u16)).map_err(|e| {
            RpcError::transport(format!(
                "cannot connect to 127.0.0.1:{port} ({e}): the engine may have exited"
            ))
        })?;
        let _ = stream.set_nodelay(true);
        let reader = stream.try_clone().map_err(|e| RpcError::transport(e.to_string()))?;
        let mut client = Client {
            transport: Transport::Tcp { stream },
            lines: spawn_line_reader(reader),
            next_id: 1,
            timeout: DEFAULT_TIMEOUT,
            log_dir: info["log_dir"].as_str().map(PathBuf::from),
        };
        client.call("rpc.auth", json!({ "token": token }))?;
        Ok(client)
    }

    /// Names this connection: the engine runs its commands with source `ai:<name>` (command
    /// journal, model history), so a person sees which agent made a change. See `client_name`.
    pub fn identify(&mut self, name: &str) -> Result<()> {
        self.call("rpc.auth", json!({ "client": name }))?;
        Ok(())
    }

    /// Calls a command or query and returns its `result`.
    pub fn call(&mut self, method: &str, params: Value) -> Result<Value> {
        let id = self.next_id;
        self.next_id += 1;
        let mut line =
            serde_json::to_string(&json!({ "jsonrpc": "2.0", "id": id, "method": method, "params": params }))
                .expect("serializable");
        line.push('\n');
        let written = match &mut self.transport {
            Transport::Child { stdin: Some(stdin), .. } => {
                stdin.write_all(line.as_bytes()).and_then(|_| stdin.flush())
            }
            Transport::Child { stdin: None, .. } => Err(std::io::Error::other("engine stdin closed")),
            Transport::Tcp { stream } => stream.write_all(line.as_bytes()),
        };
        written.map_err(|e| RpcError::transport(format!("engine connection lost ({e})")))?;

        loop {
            let line = match self.lines.recv_timeout(self.timeout) {
                Ok(l) => l,
                Err(RecvTimeoutError::Timeout) => {
                    return Err(RpcError::transport(format!(
                        "'{method}' timed out after {:?}",
                        self.timeout
                    )));
                }
                Err(RecvTimeoutError::Disconnected) => {
                    return Err(RpcError::transport(format!(
                        "engine closed the connection during '{method}'"
                    )));
                }
            };
            let Ok(msg) = serde_json::from_str::<Value>(&line) else {
                continue; // not protocol output
            };
            if msg["id"].as_u64() != Some(id) {
                continue; // notification or stale response
            }
            if let Some(err) = msg.get("error") {
                return Err(RpcError {
                    code: err["code"].as_i64().unwrap_or(-32000),
                    message: err["message"].as_str().unwrap_or("unknown error").to_owned(),
                    vf_error: err["data"]["vf_error"].as_str().map(str::to_owned),
                });
            }
            return Ok(msg.get("result").cloned().unwrap_or(Value::Null));
        }
    }

    /// True if this client owns the engine process (launched, not attached).
    pub fn owns_engine(&self) -> bool {
        matches!(self.transport, Transport::Child { .. })
    }

    /// Stops an owned engine (closes its stdin, waits up to 10 s, then kills it). An attached
    /// engine is only disconnected.
    pub fn close(mut self) {
        self.close_inner();
    }

    fn close_inner(&mut self) {
        if let Transport::Child { child, stdin } = &mut self.transport {
            drop(stdin.take()); // EOF on stdin = shutdown request
            for _ in 0..200 {
                if let Ok(Some(_)) = child.try_wait() {
                    return;
                }
                std::thread::sleep(Duration::from_millis(50));
            }
            let _ = child.kill();
            let _ = child.wait();
        }
    }
}

impl Drop for Client {
    fn drop(&mut self) {
        self.close_inner();
    }
}

/// Pretty JSON for humans and models.
pub fn pretty(v: &Value) -> String {
    serde_json::to_string_pretty(v).unwrap_or_else(|_| v.to_string())
}

/// Turns any label (an MCP client name such as "Claude Code") into a valid RPC client name:
/// 1..32 of `[A-Za-z0-9_.-]`, lower case, other characters become `-`. Empty input gives "agent".
pub fn client_name(raw: &str) -> String {
    let mut s: String = raw
        .trim()
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || matches!(c, '_' | '.' | '-') {
                c.to_ascii_lowercase()
            } else {
                '-'
            }
        })
        .take(32)
        .collect();
    while s.ends_with('-') {
        s.pop();
    }
    if s.is_empty() { "agent".to_owned() } else { s }
}

#[cfg(test)]
mod client_name_tests {
    use super::client_name;

    #[test]
    fn sanitizes_labels() {
        assert_eq!(client_name("claude-code"), "claude-code");
        assert_eq!(client_name("Claude Code"), "claude-code");
        assert_eq!(client_name("  "), "agent");
        assert_eq!(client_name("ИИ"), "agent");
        assert_eq!(client_name(&"x".repeat(40)).len(), 32);
    }
}
