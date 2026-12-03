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
}

impl LaunchOptions {
    /// Defaults for the repository layout: dev build of vfhost, debug build of the game.
    pub fn new(root: &Path, game: &str) -> Self {
        Self {
            host: host_path(root, "dev"),
            game: Some(game_path(root, game)),
            log_dir: root.join("logs"),
            paused: true,
            seed: None,
            extra_args: Vec::new(),
            inherit_stderr: false,
        }
    }
}

/// `build/vs/bin/<Config>/vfhost.exe` for `dev` | `debug` | `release`.
pub fn host_path(root: &Path, config: &str) -> PathBuf {
    let cfg = match config {
        "debug" => "Debug",
        "release" => "Release",
        _ => "RelWithDebInfo",
    };
    root.join("build").join("vs").join("bin").join(cfg).join("vfhost.exe")
}

/// A game name (`colony`) maps to `target/debug/game_colony.dll`; anything that looks like a
/// path is used as is.
pub fn game_path(root: &Path, game: &str) -> PathBuf {
    if game.ends_with(".dll") || game.contains('/') || game.contains('\\') {
        PathBuf::from(game)
    } else {
        root.join("target").join("debug").join(format!("game_{game}.dll"))
    }
}

/// The repository root: `$VF_ROOT`, else the nearest ancestor of the current directory (or of
/// this executable) that contains `AGENTS.md` and `engine/`.
pub fn find_root() -> Option<PathBuf> {
    if let Ok(root) = std::env::var("VF_ROOT") {
        return Some(PathBuf::from(root));
    }
    let is_root = |p: &Path| p.join("AGENTS.md").is_file() && p.join("engine").is_dir();
    let from_cwd =
        std::env::current_dir().ok().and_then(|d| d.ancestors().find(|p| is_root(p)).map(Path::to_path_buf));
    from_cwd.or_else(|| {
        let exe = std::env::current_exe().ok()?;
        exe.ancestors().find(|p| is_root(p)).map(Path::to_path_buf)
    })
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
                "engine not found at {} (build it: cargo xtask build)",
                opts.host.display()
            )));
        }
        let mut cmd = Command::new(&opts.host);
        cmd.arg("--headless").arg("--rpc").arg("stdio").arg("--log-dir").arg(&opts.log_dir);
        if let Some(game) = &opts.game {
            if !game.is_file() {
                return Err(RpcError::transport(format!(
                    "game module not found at {} (build it: cargo build -p game_<name>)",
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
