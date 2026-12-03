//! Colony game: 3D voxel colony sim (RimWorld / Dwarf Fortress inspired) + adventure mode.
//!
//! Roadmap phase 0: only proves the engine <-> game pipeline (logging, profiling, systems, hot
//! reload). Edit `GREETING`, run `cargo xtask watch`, and the running engine picks up the change.
#![deny(unsafe_code)]

use vf::{App, Game, Phase, SysCtx};

const GREETING: &str = "hello from Rust";

struct Colony;

impl Game for Colony {
    const NAME: &'static str = "colony";
    const VERSION: &'static str = env!("CARGO_PKG_VERSION");

    fn init(app: &mut App, reload: bool) -> vf::Result<()> {
        vf::info!("{GREETING} (colony {}, reload={reload})", Self::VERSION);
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

fn heartbeat(ctx: &mut SysCtx) {
    vf::profile_scope!("colony:heartbeat");
    let roll = ctx.rng_u64(0) % 100;
    vf::info!("heartbeat: tick {} — {GREETING} (roll {roll})", ctx.tick());
}

vf::export_game!(Colony);
