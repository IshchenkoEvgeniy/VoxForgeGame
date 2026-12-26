//! Safe Rust API for VoxForge games.
//!
//! A game is a stateless `cdylib` (docs/architecture/02-cpp-rust-boundary.md): it implements
//! [`Game`], registers systems, resources and commands in [`Game::init`] and exports itself with
//! [`export_game!`]. All `unsafe` code lives in this crate and in `vf-sys`; games use
//! `#![deny(unsafe_code)]`.
//!
//! ```ignore
//! struct MyGame;
//! impl vf::Game for MyGame {
//!     const NAME: &'static str = "my_game";
//!     const VERSION: &'static str = env!("CARGO_PKG_VERSION");
//!     fn init(app: &mut vf::App, reload: bool) -> vf::Result<()> {
//!         app.system::<()>("my_game:hello", vf::Phase::Tick).every(30).run(|ctx, _rows| {
//!             vf::info!("tick {}", ctx.tick());
//!             Ok(())
//!         })
//!     }
//! }
//! vf::export_game!(MyGame);
//! ```

extern crate self as vf; // the derive macros name this crate

mod blueprint;
pub mod command;
pub mod content;
mod creature;
pub mod ecs;
mod engine;
pub mod entity;
mod error;
pub mod event;
pub mod game;
pub mod input;
pub mod jobs;
mod life;
pub mod log;
mod particles;
pub mod profile;
pub mod query;
pub mod schema;
mod sound;
mod system;
pub mod voxel;
mod walk;
mod weather;

pub use blueprint::{Blueprint, SiteMarker, site_markers};
pub use command::{CmdCtx, Command, CommandKind, JsonOut};
pub use content::{Content, Rows};
pub use creature::{Mind, Noise, Scare, Side, Spawned};
pub use ecs::{Bundle, Component, Entity};
pub use entity::{
    Anim, AnimOver, Attach, Awake, Body, ClipEvent, Look, Mark, ModelRef, NearHit, NearQuery, Persistent,
    PointQuery, RAY_BLOCKS, RAY_ENTITIES, RayHit, RayQuery, Shake, Tint, Transform, Variant, Velocity,
    ViewModel,
};
pub use error::{Error, Result};
pub use event::Event;
pub use game::SystemBuilder;
pub use game::{App, Game};
pub use input::Input;
pub use life::{ChunkLoaded, ChunkUnloaded, Woke};
pub use particles::{Burst, Particles};
pub use query::{Iter, OptRead, OptWrite, Query, Read, Write};
pub use schema::{DVec3, IBox, IVec3, Schema, StringId, Vec3};
pub use sound::{Emitter, Sound};
pub use system::{Day, Phase, Resource, Saves, SimTime, SysCtx, SystemFn, Weather};
pub use vf_macros::Schema;
pub use vf_sys as sys;
pub use voxel::{ChannelStorage, Light, VoxelChange, VoxelChannel, VoxelEdit};
pub use walk::Walk;
pub use weather::{Lightning, PointLight};
