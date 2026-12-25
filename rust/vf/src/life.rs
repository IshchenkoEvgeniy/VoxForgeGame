//! Chunks and entities that come and go (docs/architecture/03-ecs-and-simulation.md, "События"; ADR-088).
//!
//! Plants grow by the rules `changes` of the content, also for the time they were not loaded. What the game
//! computes itself — a furnace, hunger — is made up for here:
//!
//! ```ignore
//! for woke in ctx.events::<vf::Woke>()? { /* woke.slept ticks were missed */ }
//! ```

use vf_sys as sys;

use crate::ecs::Entity;
use crate::event::Event;
use crate::schema::IVec3;

/// A chunk is there from this tick on.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:chunk_loaded")]
pub struct ChunkLoaded {
    /// Times 32: its first voxel.
    pub chunk: IVec3,
    /// 1: just as the generator makes it.
    pub fresh: u32,
    /// Ticks it was not loaded, to about a second; 0: unknown.
    pub slept: u64,
}

impl ChunkLoaded {
    /// Its voxels, max exclusive.
    pub fn area(&self) -> sys::VfIBox {
        let at = |c: i32, by: i32| (c + by) * 32;
        let corner =
            |by| sys::VfIVec3 { x: at(self.chunk.x, by), y: at(self.chunk.y, by), z: at(self.chunk.z, by) };
        sys::VfIBox { min: corner(0), max: corner(1) }
    }
}

impl Event for ChunkLoaded {
    const NAME: &'static str = sys::VF_EVENT_CHUNK_LOADED;
}
const _: () = assert!(size_of::<ChunkLoaded>() == size_of::<sys::VfChunkEvent>());

/// A chunk is not loaded any more; its persistent entities sleep.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:chunk_unloaded")]
pub struct ChunkUnloaded {
    pub chunk: IVec3,
    /// 1: nothing in it was changed, the generator makes it again.
    pub fresh: u32,
    /// Always 0.
    pub slept: u64,
}

impl Event for ChunkUnloaded {
    const NAME: &'static str = sys::VF_EVENT_CHUNK_UNLOADED;
}
const _: () = assert!(size_of::<ChunkUnloaded>() == size_of::<sys::VfChunkEvent>());

/// An entity is back with its chunk.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:woke")]
pub struct Woke {
    pub who: Entity,
    /// Ticks; 0: unknown.
    pub slept: u64,
}

impl Event for Woke {
    const NAME: &'static str = sys::VF_EVENT_WOKE;
}
const _: () = assert!(size_of::<Woke>() == size_of::<sys::VfWoke>());
