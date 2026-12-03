//! Safe Rust API for VoxForge games.
//!
//! A game is a stateless `cdylib` (docs/architecture/02-cpp-rust-boundary.md): it implements
//! [`Game`], registers systems in [`Game::init`] and exports itself with [`export_game!`].
//! All `unsafe` code lives in this crate and in `vf-sys`; games use `#![deny(unsafe_code)]`.
//!
//! ```ignore
//! struct MyGame;
//! impl vf::Game for MyGame {
//!     const NAME: &'static str = "my_game";
//!     const VERSION: &'static str = env!("CARGO_PKG_VERSION");
//!     fn init(app: &mut vf::App, reload: bool) -> vf::Result<()> {
//!         app.system("my_game:hello", vf::Phase::Tick, 30, |ctx| vf::info!("tick {}", ctx.tick()))
//!     }
//! }
//! vf::export_game!(MyGame);
//! ```

mod engine;
mod error;
pub mod game;
pub mod log;
pub mod profile;
mod system;

pub use error::{Error, Result};
pub use game::{App, Game};
pub use system::{Phase, SysCtx};
pub use vf_sys as sys;
