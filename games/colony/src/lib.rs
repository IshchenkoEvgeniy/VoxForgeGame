//! Colony game: 3D voxel colony sim (RimWorld / Dwarf Fortress inspired) + adventure mode.
//!
//! Roadmap phase 1: proves the engine <-> game pipeline end to end — systems, an engine-owned
//! resource that survives hot reload, and a command any client (vfctl, MCP, scenarios) can call.
//! Edit `GREETING`, run `cargo xtask watch`, and the running engine picks up the change.
#![deny(unsafe_code)]

use vf::{App, CmdCtx, Command, Game, JsonOut, Phase, Resource, StringId, SysCtx};

const GREETING: &str = "hello from Rust";

struct Colony;

impl Game for Colony {
    const NAME: &'static str = "colony";
    const VERSION: &'static str = env!("CARGO_PKG_VERSION");

    fn init(app: &mut App, reload: bool) -> vf::Result<()> {
        vf::info!("{GREETING} (colony {}, reload={reload})", Self::VERSION);
        app.resource::<Stats>()?;
        app.command::<Say>()?;
        // Once per second at the default 30 TPS.
        app.system("colony:heartbeat", Phase::Tick, 30, heartbeat)?;
        Ok(())
    }

    fn before_reload() {
        vf::info!("colony: before reload");
    }

    fn shutdown() {
        vf::info!("colony: shutdown");
    }
}

/// Colony-wide counters (phase 1 placeholder for real colony state).
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "colony:stats")]
pub struct Stats {
    /// Heartbeats since the world started (survives hot reload).
    pub heartbeats: u64,
    /// Lines said through colony.say.
    pub lines_said: u64,
    /// Last random roll of the heartbeat, 0..99.
    pub last_roll: u32,
}

impl Resource for Stats {
    const NAME: &'static str = "colony:stats";
}

fn heartbeat(ctx: &mut SysCtx) -> vf::Result<()> {
    vf::profile_scope!("colony:heartbeat");
    let roll = (ctx.rng_u64(0) % 100) as u32;
    let tick = ctx.tick();
    let stats = ctx.resource_mut::<Stats>()?;
    stats.heartbeats += 1;
    stats.last_roll = roll;
    vf::info!("heartbeat: tick {tick} — {GREETING} (roll {roll}, #{})", stats.heartbeats);
    Ok(())
}

/// Makes the colony say a line in the log (a test command for tools and AI agents).
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "colony.say")]
pub struct Say {
    /// Text to log; must not be empty.
    pub text: StringId,
    /// How many times to say it, 1..=10.
    #[vf(default = 1)]
    pub times: u32,
}

impl Command for Say {
    const NAME: &'static str = "colony.say";
    const EXAMPLE: &'static str = r#"{"text": "hello", "times": 2}"#;

    fn validate(&self, _ctx: &mut CmdCtx) -> vf::Result<()> {
        if self.text.is_empty() {
            return Err(vf::Error::validation("'text' must not be empty"));
        }
        if !(1..=10).contains(&self.times) {
            return Err(vf::Error::validation(format!("'times' must be in 1..=10, got {}", self.times)));
        }
        Ok(())
    }

    fn apply(&self, ctx: &mut CmdCtx, out: &mut JsonOut) -> vf::Result<()> {
        let tick = ctx.tick();
        for _ in 0..self.times {
            vf::info!("colony says: {}", self.text);
        }
        let total = ctx.with_resource_mut(|s: &mut Stats| {
            s.lines_said += u64::from(self.times);
            s.lines_said
        })?;
        out.begin_object()
            .field_u64("tick", tick)
            .field_u64("said", u64::from(self.times))
            .field_u64("lines_said_total", total)
            .end_object();
        Ok(())
    }
}

vf::export_game!(Colony);
