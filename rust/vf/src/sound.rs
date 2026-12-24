//! Sounds (docs/architecture/12-audio.md; ADR-077): files of the packs in `<pack>/sounds/`.
//!
//! ```ignore
//! ctx.send(&[vf::Sound::new("mygame:hit").at(pos), vf::Sound::new("mygame:click")])?;
//! ctx.spawn((&[transform][..], &[vf::Emitter::new("mygame:fire")][..]))?;
//! ```
//!
//! What a sound is like (its files, how far it is heard, how much its pitch varies) is content.

use vf_sys as sys;

use crate::ecs::{Component, Entity};
use crate::event::Event;
use crate::schema::{DVec3, StringId};

/// Send this event and the engine plays the sound once. Nothing of the simulation depends on it.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:sound")]
pub struct Sound {
    /// Metres; with `at`: from the origin of that entity.
    pub pos: DVec3,
    /// The entity the sound goes along with, or none.
    pub at: Entity,
    pub sound: StringId,
    /// 1: as in its file.
    pub volume: f32,
    pub pitch: f32,
}

impl Event for Sound {
    const NAME: &'static str = sys::VF_EVENT_SOUND;
}
const _: () = assert!(size_of::<Sound>() == size_of::<sys::VfSound>());

impl Sound {
    /// `"pack:name"`. Without a place it suits sounds that are heard everywhere (`range = 0`).
    pub fn new(sound: &str) -> Self {
        Self::of(StringId::new(sound))
    }

    pub fn of(sound: StringId) -> Self {
        Self { pos: DVec3::default(), at: Entity::default(), sound, volume: 1.0, pitch: 1.0 }
    }

    pub fn at(self, pos: DVec3) -> Self {
        Self { pos, ..self }
    }

    /// Goes along with an entity.
    pub fn with(self, entity: Entity) -> Self {
        Self { at: entity, ..self }
    }

    pub fn volume(self, volume: f32) -> Self {
        Self { volume, ..self }
    }

    pub fn pitch(self, pitch: f32) -> Self {
        Self { pitch, ..self }
    }
}

/// A loop that plays while the entity has it: a fire, the wind, music (a sound with `range = 0` needs no
/// [`Transform`](crate::Transform)). Another `sound` fades in while the old one fades out.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:emitter")]
pub struct Emitter {
    pub sound: StringId,
    /// 0: silent.
    pub volume: f32,
    pub pitch: f32,
}

impl Component for Emitter {
    const NAME: &'static str = sys::VF_COMPONENT_EMITTER;
}
const _: () = assert!(size_of::<Emitter>() == size_of::<sys::VfEmitter>());

impl Emitter {
    pub fn new(sound: &str) -> Self {
        Self { sound: StringId::new(sound), volume: 1.0, pitch: 1.0 }
    }
}
