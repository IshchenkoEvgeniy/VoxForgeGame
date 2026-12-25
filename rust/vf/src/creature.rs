//! Creatures (docs/architecture/06-world-systems.md, "Существа"; ADR-089): `<pack>/creatures/*.toml` says what
//! they notice and what they do. The game marks who can be noticed and does what follows:
//!
//! ```ignore
//! ctx.spawn((&[transform][..], &[vf::Side::new("hero")][..]))?;
//! if mind.close() && mind.is_doing("chase") { /* bite mind.target */ }
//! ctx.send(&[vf::Scare { who, from: hero, seconds: 6.0, ..Default::default() }])?;
//! ```

use vf_sys as sys;

use crate::ecs::{Component, Entity};
use crate::event::Event;
use crate::schema::{DVec3, StringId};

/// What a creature has in mind. The engine writes it; the game reads it and may switch it off.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:mind")]
pub struct Mind {
    /// Whom it is about.
    pub target: Entity,
    /// Where it noticed the target last.
    pub known: DVec3,
    /// Wanders around this place.
    pub home: DVec3,
    pub dice: u64,
    /// `pack:name`.
    pub kind: StringId,
    /// The rule it follows: `name`, or what it does (`chase`).
    pub doing: StringId,
    /// Seconds since it noticed the target; below 0: never.
    pub since: f32,
    /// Seconds it is still scared.
    pub scared: f32,
    /// Seconds it does this.
    pub time: f32,
    pub wait: f32,
    pub think: u32,
    /// `vf::sys::VF_MIND_*`.
    pub flags: u32,
}

impl Component for Mind {
    const NAME: &'static str = sys::VF_COMPONENT_MIND;
}
const _: () = assert!(size_of::<Mind>() == size_of::<sys::VfMind>());

impl Mind {
    /// It sees the target and is as near as its rule wants.
    pub fn close(&self) -> bool {
        self.flags & sys::VF_MIND_CLOSE != 0
    }

    pub fn sees(&self) -> bool {
        self.flags & sys::VF_MIND_SEES != 0
    }

    pub fn is_doing(&self, name: &str) -> bool {
        self.doing == StringId::new(name)
    }

    /// The game moves it for a while (a jump, a blow), or gives it back.
    pub fn set_off(&mut self, off: bool) {
        self.flags = if off { self.flags | sys::VF_MIND_OFF } else { self.flags & !sys::VF_MIND_OFF };
    }
}

/// Creatures can notice this entity.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:side")]
pub struct Side {
    /// The name that the rules of creatures use.
    pub side: StringId,
    /// Times the distance it is seen from.
    pub visible: f32,
    /// Times the distance its steps are heard from; 0: sneaks.
    pub loud: f32,
}

impl Component for Side {
    const NAME: &'static str = sys::VF_COMPONENT_SIDE;
}
const _: () = assert!(size_of::<Side>() == size_of::<sys::VfSide>());

impl Default for Side {
    fn default() -> Self {
        Self { side: StringId::default(), visible: 1.0, loud: 1.0 }
    }
}

impl Side {
    pub fn new(side: &str) -> Self {
        Self { side: StringId::new(side), ..Self::default() }
    }
}

/// Send this: whoever cares for the side of `who` hears it so many metres away.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:noise")]
pub struct Noise {
    pub pos: DVec3,
    pub who: Entity,
    /// Metres.
    pub loud: f32,
}

impl Event for Noise {
    const NAME: &'static str = sys::VF_EVENT_NOISE;
}
const _: () = assert!(size_of::<Noise>() == size_of::<sys::VfNoise>());

/// Send this to a creature that was hit: rules with `scared = true` hold for so many seconds.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:scare")]
pub struct Scare {
    pub who: Entity,
    /// It knows who did it, if that one has a [`Side`].
    pub from: Entity,
    pub seconds: f32,
}

impl Event for Scare {
    const NAME: &'static str = sys::VF_EVENT_SCARE;
}
const _: () = assert!(size_of::<Scare>() == size_of::<sys::VfScare>());

/// A creature has appeared.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:spawned")]
pub struct Spawned {
    pub who: Entity,
    pub kind: StringId,
    /// 1: by the rules of `spawn` of its kind; 0: somebody called it (`creature.spawn`).
    pub natural: u32,
}

impl Event for Spawned {
    const NAME: &'static str = sys::VF_EVENT_SPAWNED;
}
const _: () = assert!(size_of::<Spawned>() == size_of::<sys::VfSpawned>());
