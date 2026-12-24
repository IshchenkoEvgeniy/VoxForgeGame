//! Particles (docs/architecture/05-rendering.md, "Частицы"; ADR-080): files of the packs in `<pack>/particles/`.
//!
//! ```ignore
//! ctx.send(&[vf::Burst::new("mygame:shards").at(pos).towards(normal).block(state)])?;
//! ctx.spawn((&[transform][..], &[vf::Particles::new("mygame:smoke")][..]))?;
//! ```
//!
//! How many there are and how they fly is content.

use vf_sys as sys;

use crate::ecs::{Component, Entity};
use crate::event::Event;
use crate::schema::{DVec3, StringId, Vec3};

/// Send this event and the engine throws the particles once. Nothing of the simulation depends on it.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:burst")]
pub struct Burst {
    /// Metres; with `at`: from the origin of that entity.
    pub pos: DVec3,
    /// The entity it begins at, or none.
    pub at: Entity,
    /// Where to, any length.
    pub dir: Vec3,
    pub particles: StringId,
    /// The block whose pieces fly (particles with `block`).
    pub state: u32,
    /// Times the count of the pack, up to 10.
    pub amount: f32,
}

impl Event for Burst {
    const NAME: &'static str = sys::VF_EVENT_BURST;
}
const _: () = assert!(size_of::<Burst>() == size_of::<sys::VfBurst>());

impl Burst {
    /// `"pack:name"`, upwards.
    pub fn new(particles: &str) -> Self {
        Self::of(StringId::new(particles))
    }

    pub fn of(particles: StringId) -> Self {
        Self {
            pos: DVec3::default(),
            at: Entity::default(),
            dir: Vec3 { x: 0.0, y: 1.0, z: 0.0 },
            particles,
            state: 0,
            amount: 1.0,
        }
    }

    pub fn at(self, pos: DVec3) -> Self {
        Self { pos, ..self }
    }

    /// Begins at an entity.
    pub fn from(self, entity: Entity) -> Self {
        Self { at: entity, ..self }
    }

    pub fn towards(self, dir: Vec3) -> Self {
        Self { dir, ..self }
    }

    pub fn block(self, state: sys::VfVoxelState) -> Self {
        Self { state, ..self }
    }

    pub fn amount(self, amount: f32) -> Self {
        Self { amount, ..self }
    }
}

/// Particles that come out of the entity while it has this: smoke, sparks. Needs a
/// [`Transform`](crate::Transform).
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:particles")]
pub struct Particles {
    pub particles: StringId,
    /// Times the rate of the pack, up to 10; 0: none.
    pub amount: f32,
    /// Metres from the entity.
    pub offset: Vec3,
    pub state: u32,
}

impl Component for Particles {
    const NAME: &'static str = sys::VF_COMPONENT_PARTICLES;
}
const _: () = assert!(size_of::<Particles>() == size_of::<sys::VfParticles>());

impl Particles {
    pub fn new(particles: &str) -> Self {
        Self { particles: StringId::new(particles), amount: 1.0, offset: Vec3::default(), state: 0 }
    }
}
