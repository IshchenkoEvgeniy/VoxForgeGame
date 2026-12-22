//! vf-mcp — Model Context Protocol server (stdio) for the VoxForge engine.
//!
//! Every engine command or query flagged `ai_exposed` becomes an MCP tool automatically: the
//! name is the command name with `.` replaced by `_` (`sim.step` -> `sim_step`), the description
//! is its doc comment and the input schema is its params JSON Schema
//! (docs/architecture/09-ai-integration.md). A few fixed tools manage the connection:
//! `engine_launch`, `engine_attach`, `engine_call`, `scenario_run`.
//!
//! The server only forwards registered commands: no shell, no arbitrary code.

use serde_json::{Map, Value, json};
use std::io::{BufRead, Write};
use std::path::PathBuf;
use vf_client::{
    Client, LaunchOptions, RpcError, client_name, current_project, default_game, engine_root, pretty,
    resolve_game, scenario,
};

const SERVER_NAME: &str = "vf-mcp";
const SUPPORTED_VERSIONS: &[&str] = &["2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"];

const INSTRUCTIONS: &str = "\
Controls the VoxForge voxel engine. Start with engine_launch (headless, paused) or engine_attach \
(to an engine started with `vfctl launch` or `cargo xtask run`). Then every engine command is a \
tool: sim_step advances ticks, log_read reads logs, cmd_describe explains any command, \
engine_status shows state. Game commands appear after a game is loaded (the default game comes from VF_GAME). \
scenario_run runs a *.scenario.toml test in a fresh engine.";

struct Server {
    /// Engine checkout (vfhost lives here).
    engine: Option<PathBuf>,
    /// The project this session works in (game or engine repository): game dll, logs, scenarios.
    project: PathBuf,
    client: Option<Client>,
    /// Name the engine records as the source of this session's commands (`ai:<name>`): the MCP
    /// client's `clientInfo.name`, sanitized.
    client_name: String,
    /// MCP tool name -> engine command name, for the dynamic tools.
    dynamic: Vec<(String, String, Value)>, // (tool, command, tool json)
    out: std::io::Stdout,
}

fn main() {
    let mut server = Server {
        engine: engine_root(),
        project: current_project(),
        client: None,
        client_name: client_name("agent"),
        dynamic: Vec::new(),
        out: std::io::stdout(),
    };
    let stdin = std::io::stdin();
    for line in stdin.lock().lines() {
        let Ok(line) = line else { break };
        if line.trim().is_empty() {
            continue;
        }
        let msg: Value = match serde_json::from_str(&line) {
            Ok(v) => v,
            Err(e) => {
                server.send(&json!({ "jsonrpc": "2.0", "id": null, "error": { "code": -32700, "message": format!("parse error: {e}") } }));
                continue;
            }
        };
        server.handle(&msg);
    }
    if let Some(c) = server.client.take() {
        c.close();
    }
}

impl Server {
    fn send(&mut self, v: &Value) {
        let mut s = serde_json::to_string(v).expect("serializable");
        s.push('\n');
        let _ = self.out.write_all(s.as_bytes());
        let _ = self.out.flush();
    }

    fn notify_tools_changed(&mut self) {
        self.send(&json!({ "jsonrpc": "2.0", "method": "notifications/tools/list_changed" }));
    }

    fn handle(&mut self, msg: &Value) {
        let method = msg["method"].as_str().unwrap_or("");
        let Some(id) = msg.get("id").cloned() else {
            return; // notifications (initialized, cancelled, ...) need no answer
        };
        let result = match method {
            "initialize" => Ok(self.initialize(&msg["params"])),
            "ping" => Ok(json!({})),
            "tools/list" => Ok(json!({ "tools": self.tools() })),
            "tools/call" => Ok(self.call_tool(&msg["params"])),
            _ => Err((-32601, format!("method '{method}' is not supported"))),
        };
        let reply = match result {
            Ok(r) => json!({ "jsonrpc": "2.0", "id": id, "result": r }),
            Err((code, m)) => json!({ "jsonrpc": "2.0", "id": id, "error": { "code": code, "message": m } }),
        };
        self.send(&reply);
    }

    fn initialize(&mut self, params: &Value) -> Value {
        if let Some(name) = params["clientInfo"]["name"].as_str() {
            self.client_name = client_name(name);
        }
        let requested = params["protocolVersion"].as_str().unwrap_or(SUPPORTED_VERSIONS[0]);
        let version = if SUPPORTED_VERSIONS.contains(&requested) { requested } else { SUPPORTED_VERSIONS[0] };
        json!({
            "protocolVersion": version,
            "capabilities": { "tools": { "listChanged": true } },
            "serverInfo": { "name": SERVER_NAME, "version": env!("CARGO_PKG_VERSION") },
            "instructions": INSTRUCTIONS,
        })
    }

    fn static_tools() -> Vec<Value> {
        vec![
            json!({
                "name": "engine_launch",
                "description": "Starts a fresh headless VoxForge engine owned by this session (stopped when the session ends) and loads a game. Starts paused: advance time with sim_step. Afterwards all engine and game commands are available as tools.",
                "inputSchema": { "type": "object", "properties": {
                    "game": { "type": "string", "description": "game name (<project>/target/debug/game_<name>.dll), a dll path, or \"none\"; default: $VF_GAME" },
                    "paused": { "type": "boolean", "default": true },
                    "seed": { "type": "integer", "minimum": 0, "description": "world seed for reproducible runs" },
                    "args": { "type": "array", "items": { "type": "string" }, "description": "extra vfhost arguments, e.g. [\"--tick-rate\", \"60\"]" },
                    "restart": { "type": "boolean", "default": false, "description": "stop the current engine first" }
                }, "additionalProperties": false }
            }),
            json!({
                "name": "engine_attach",
                "description": "Connects to an engine that is already running with RPC enabled (dev builds by default; e.g. started with `vfctl launch` or `cargo xtask run`).",
                "inputSchema": { "type": "object", "properties": {
                    "rpc_file": { "type": "string", "description": "default: <repo>/.vf/rpc.json" }
                }, "additionalProperties": false }
            }),
            json!({
                "name": "engine_call",
                "description": "Calls any engine command or query by its exact name (including ones not exposed as tools). Use cmd_describe to see a command's params.",
                "inputSchema": { "type": "object", "properties": {
                    "method": { "type": "string", "description": "e.g. \"sim.step\"" },
                    "params": { "type": "object", "description": "command arguments" }
                }, "required": ["method"], "additionalProperties": false }
            }),
            json!({
                "name": "scenario_run",
                "description": "Runs scenario tests (*.scenario.toml) each in its own fresh headless engine and returns a pass/fail report. Does not touch the connected engine.",
                "inputSchema": { "type": "object", "properties": {
                    "path": { "type": "string", "description": "scenario file or directory, relative to the project root (default: scenarios)" }
                }, "additionalProperties": false }
            }),
        ]
    }

    fn tools(&mut self) -> Vec<Value> {
        let mut tools = Self::static_tools();
        tools.extend(self.dynamic.iter().map(|(_, _, t)| t.clone()));
        tools
    }

    /// Rebuilds the dynamic tool list from the engine's command registry.
    fn refresh(&mut self) {
        self.dynamic.clear();
        let Some(client) = self.client.as_mut() else { return };
        let Ok(list) = client.call("cmd.list", json!({ "full": true })) else { return };
        let reserved: Vec<String> =
            Self::static_tools().iter().filter_map(|t| t["name"].as_str().map(str::to_owned)).collect();
        for c in list.as_array().cloned().unwrap_or_default() {
            let exposed = c["flags"].as_array().is_some_and(|f| f.iter().any(|x| x == "ai_exposed"));
            let Some(name) = c["name"].as_str() else { continue };
            let tool = name.replace(['.', ':'], "_");
            if !exposed || reserved.contains(&tool) || tool.len() > 64 {
                continue;
            }
            let mut schema = c["params"].clone();
            if !schema.is_object() {
                schema = json!({ "type": "object" });
            }
            let description = format!(
                "{} [{} `{}`, {}]",
                c["doc"].as_str().unwrap_or(""),
                c["kind"].as_str().unwrap_or("command"),
                name,
                c["owner"].as_str().unwrap_or("engine")
            );
            let t = json!({ "name": tool, "description": description, "inputSchema": schema });
            self.dynamic.push((tool, name.to_owned(), t));
        }
    }

    fn set_client(&mut self, client: Option<Client>) {
        if let Some(old) = self.client.take() {
            old.close();
        }
        self.client = client;
        self.refresh();
        self.notify_tools_changed();
    }

    fn call_tool(&mut self, params: &Value) -> Value {
        let name = params["name"].as_str().unwrap_or("");
        let args = match params.get("arguments") {
            Some(Value::Object(m)) => Value::Object(m.clone()),
            _ => Value::Object(Map::new()),
        };
        let r = match name {
            "engine_launch" => self.launch(&args),
            "engine_attach" => self.attach(&args),
            "engine_call" => {
                let method = args["method"].as_str().unwrap_or("").to_owned();
                let p = args.get("params").cloned().unwrap_or(json!({}));
                self.forward(&method, p)
            }
            "scenario_run" => self.scenario(&args),
            _ => match self.dynamic.iter().find(|(t, _, _)| t == name).map(|(_, c, _)| c.clone()) {
                Some(cmd) => self.forward(&cmd, args),
                None => Err(format!(
                    "unknown tool '{name}'{}",
                    if self.client.is_none() {
                        ": no engine connected (use engine_launch or engine_attach)"
                    } else {
                        ""
                    }
                )),
            },
        };
        match r {
            Ok(v) => json!({ "content": [{ "type": "text", "text": pretty(&v) }], "isError": false }),
            Err(e) => json!({ "content": [{ "type": "text", "text": e }], "isError": true }),
        }
    }

    fn forward(&mut self, method: &str, params: Value) -> Result<Value, String> {
        let client =
            self.client.as_mut().ok_or("no engine connected: call engine_launch or engine_attach first")?;
        let r = client.call(method, params);
        match &r {
            Err(RpcError { code: -32099, .. }) => {
                // transport failure: the engine is gone
                self.client = None;
                self.dynamic.clear();
                self.notify_tools_changed();
            }
            Ok(_) if method == "engine.shutdown" => {
                if let Some(c) = self.client.take() {
                    c.close();
                }
                self.dynamic.clear();
                self.notify_tools_changed();
            }
            Ok(_) if method == "game.reload" => {
                self.refresh();
                self.notify_tools_changed();
            }
            _ => {}
        }
        r.map_err(|e| e.to_string())
    }

    fn engine(&self) -> Result<PathBuf, String> {
        self.engine
            .clone()
            .ok_or_else(|| "cannot find the VoxForge engine checkout (set VF_ENGINE_DIR)".into())
    }

    fn launch(&mut self, args: &Value) -> Result<Value, String> {
        if self.client.is_some() && !args["restart"].as_bool().unwrap_or(false) {
            return Err("an engine is already connected: pass restart=true or call engine_shutdown".into());
        }
        let engine = self.engine()?;
        let game = args["game"].as_str().map_or_else(default_game, str::to_owned);
        let mut opts = LaunchOptions::new(&engine, resolve_game(&self.project, &game), &self.project);
        opts.paused = args["paused"].as_bool().unwrap_or(true);
        opts.seed = args["seed"].as_u64();
        opts.extra_args = args["args"]
            .as_array()
            .map(|a| a.iter().filter_map(|v| v.as_str().map(str::to_owned)).collect())
            .unwrap_or_default();
        if let Some(c) = self.client.take() {
            c.close();
        }
        let mut client = Client::launch(&opts).map_err(|e| e.to_string())?;
        client.identify(&self.client_name).map_err(|e| e.to_string())?;
        let status = client.call("engine.status", json!({})).map_err(|e| e.to_string())?;
        self.set_client(Some(client));
        Ok(
            json!({ "status": status, "tools": self.dynamic.iter().map(|(t, _, _)| t.clone()).collect::<Vec<_>>() }),
        )
    }

    fn attach(&mut self, args: &Value) -> Result<Value, String> {
        let path = match args["rpc_file"].as_str() {
            Some(p) => PathBuf::from(p),
            None => self.project.join(".vf").join("rpc.json"),
        };
        let mut client = Client::attach(&path).map_err(|e| e.to_string())?;
        client.identify(&self.client_name).map_err(|e| e.to_string())?;
        let status = client.call("engine.status", json!({})).map_err(|e| e.to_string())?;
        self.set_client(Some(client));
        Ok(
            json!({ "status": status, "tools": self.dynamic.iter().map(|(t, _, _)| t.clone()).collect::<Vec<_>>() }),
        )
    }

    fn scenario(&mut self, args: &Value) -> Result<Value, String> {
        let engine = self.engine()?;
        let rel = args["path"].as_str().unwrap_or("scenarios");
        let path = if PathBuf::from(rel).is_absolute() { PathBuf::from(rel) } else { self.project.join(rel) };
        let mut files = Vec::new();
        scenario::collect_files(&path, &mut files)?;
        files.sort();
        if files.is_empty() {
            return Err(format!("no *.scenario.toml under {}", path.display()));
        }
        let reports: Vec<scenario::Report> = files.iter().map(|f| scenario::run_file(&engine, f)).collect();
        let pass = reports.iter().all(|r| r.pass);
        Ok(
            json!({ "pass": pass, "scenarios": reports.iter().map(scenario::Report::to_json).collect::<Vec<_>>() }),
        )
    }
}
