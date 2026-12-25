//! Lightning and lights that are carried (docs/architecture/06-world-systems.md, "Погода"; ADR-094).

use vf_sys as sys;

use crate::ecs::Component;
use crate::event::Event;
use crate::schema::{DVec3, Vec3};

/// The engine sends it when lightning strikes near a source of interest. What it does there is up to the game.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:lightning")]
pub struct Lightning {
    /// Metres, on top of the highest block there.
    pub pos: DVec3,
    /// 0..1.
    pub power: f32,
}

impl Event for Lightning {
    const NAME: &'static str = sys::VF_EVENT_LIGHTNING;
}
const _: () = assert!(size_of::<Lightning>() == size_of::<sys::VfLightning>());

/// Light that goes with the entity: a torch in a hand. For the picture only: `ctx.voxels().light` and the
/// creatures do not see it. Of all, the eight nearest to the eye shine. Needs a [`Transform`](crate::Transform).
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:light")]
pub struct PointLight {
    /// 0..1 each.
    pub color: Vec3,
    /// Metres, up to 14; 0: off.
    pub radius: f32,
    /// Metres from the entity.
    pub offset: Vec3,
    /// 0: steady, 1: like a fire in the wind.
    pub flicker: f32,
}

impl Component for PointLight {
    const NAME: &'static str = sys::VF_COMPONENT_LIGHT;
}
const _: () = assert!(size_of::<PointLight>() == size_of::<sys::VfPointLight>());

impl PointLight {
    /// The warm light of a flame.
    pub fn torch() -> Self {
        Self {
            color: Vec3 { x: 1.0, y: 0.66, z: 0.32 },
            radius: 11.0,
            offset: Vec3 { x: 0.0, y: 1.4, z: 0.0 },
            flicker: 0.5,
        }
    }
}
