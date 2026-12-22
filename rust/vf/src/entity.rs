//! Entities in the world (docs/architecture/03-ecs-and-simulation.md, "Сущности в мире"; ADR-056).
//!
//! These components belong to the engine: spawn entities with them, do not register them. The engine
//! draws what has a [`Transform`] and a [`ModelRef`], moves it by its [`Velocity`], plays the clips
//! of its [`Anim`] and tells about their events with [`ClipEvent`].
//!
//! ```ignore
//! let at = [vf::Transform { pos, ..Default::default() }];
//! let look = [vf::ModelRef { model: vf::StringId::new("nature:slime") }];
//! let walk = [vf::Anim { clip: vf::StringId::new("hop"), ..Default::default() }];
//! ctx.spawn((&at[..], &look[..], &walk[..], &[vf::Persistent::default()][..]))?;
//! ```

use vf_sys as sys;

use crate::ecs::{Component, Entity, component_id};
use crate::event::Event;
use crate::schema::{DVec3, StringId, Vec3};
use crate::system::SysCtx;
use crate::{Error, Result};

macro_rules! engine_component {
    ($t:ident, $c:ident, $name:ident) => {
        impl Component for $t {
            const NAME: &'static str = sys::$name;
        }
        const _: () =
            assert!(size_of::<$t>() == size_of::<sys::$c>() && align_of::<$t>() == align_of::<sys::$c>());
    };
}

/// Where an entity stands. Drawn smoothly between the ticks.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:transform")]
pub struct Transform {
    /// Metres; the origin of the model: feet, in the middle.
    pub pos: DVec3,
    /// Degrees about X, then Y, then Z; y = 0 looks to +Z, 90 to +X.
    pub rot: Vec3,
    pub scale: f32,
}
engine_component!(Transform, VfTransform, VF_COMPONENT_TRANSFORM);

impl Default for Transform {
    fn default() -> Self {
        Self { pos: DVec3::default(), rot: Vec3::default(), scale: 1.0 }
    }
}

/// Moves the transform every tick after the systems of `Phase::Tick`. No collisions yet.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:velocity")]
pub struct Velocity {
    /// Metres per second, world axes.
    pub linear: Vec3,
    /// Degrees per second about Y.
    pub turn: f32,
}
engine_component!(Velocity, VfVelocity, VF_COMPONENT_VELOCITY);

/// The voxel model that is drawn, `"pack:name"` of `<pack>/entities/<name>.vfmodel.toml`.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:model")]
pub struct ModelRef {
    pub model: StringId,
}
engine_component!(ModelRef, VfModelRef, VF_COMPONENT_MODEL);

/// Plays clips of the model. Write `clip`, `speed`, `fade` and `restart`; the engine keeps the rest.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:anim")]
pub struct Anim {
    /// Wanted clip; empty: the model at rest.
    pub clip: StringId,
    pub speed: f32,
    /// Seconds from the old clip to the new one.
    pub fade: f32,
    /// 1: start the clip again.
    pub restart: u32,
    pub playing: StringId,
    /// Seconds since the start of `playing` (loops wrap around).
    pub time: f32,
    pub from: StringId,
    pub from_time: f32,
    pub blend: f32,
    /// 1 when a clip that plays once has ended.
    pub finished: u32,
}
engine_component!(Anim, VfAnim, VF_COMPONENT_ANIM);

impl Default for Anim {
    fn default() -> Self {
        Self {
            clip: StringId::EMPTY,
            speed: 1.0,
            fade: 0.2,
            restart: 0,
            playing: StringId::EMPTY,
            time: 0.0,
            from: StringId::EMPTY,
            from_time: 0.0,
            blend: 1.0,
            finished: 0,
        }
    }
}

/// Held by another entity: an item in a hand, at the end of the bone.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:attach")]
pub struct Attach {
    pub to: Entity,
    pub bone: StringId,
    /// Metres, axes of the bone.
    pub offset: Vec3,
    /// Degrees.
    pub rot: Vec3,
    pub scale: f32,
}
engine_component!(Attach, VfAttach, VF_COMPONENT_ATTACH);

impl Default for Attach {
    fn default() -> Self {
        Self {
            to: Entity::NULL,
            bone: StringId::EMPTY,
            offset: Vec3::default(),
            rot: Vec3::default(),
            scale: 1.0,
        }
    }
}

/// Part of the world: a number for life; sleeps while its chunk is not loaded and wakes with it.
/// Keep the number, not the [`Entity`], in links that must outlive a sleep.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:persistent")]
pub struct Persistent {
    /// 0: the engine gives one at the start of the next tick.
    pub number: u64,
}
engine_component!(Persistent, VfPersistent, VF_COMPONENT_PERSISTENT);

/// Tag: never sleeps and never goes with its chunk (the hero).
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:awake")]
pub struct Awake {}

impl Component for Awake {
    const NAME: &'static str = sys::VF_COMPONENT_AWAKE;
}

/// An animation reached an event of its clip ("step", "hit").
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:clip_event")]
pub struct ClipEvent {
    pub who: Entity,
    pub name: StringId,
    pub clip: StringId,
}

impl Event for ClipEvent {
    const NAME: &'static str = sys::VF_EVENT_CLIP;
}
const _: () = assert!(size_of::<ClipEvent>() == size_of::<sys::VfClipEvent>());

/// A search of [`SysCtx::near`]: the `max` nearest within `radius` (up to 256 m).
pub type NearQuery = sys::VfNearQuery;

/// What [`SysCtx::near`] found.
#[derive(Clone, Copy, Debug, Default)]
#[repr(C)]
pub struct NearHit {
    pub entity: Entity,
    pub distance: f32,
    _pad: u32,
}
const _: () = assert!(size_of::<NearHit>() == size_of::<sys::VfNearHit>());

/// Hits of a batch of searches.
pub struct Near {
    hits: Vec<NearHit>,
    ranges: Vec<(usize, usize)>,
}

impl Near {
    /// Hits of query `i`, nearest first.
    pub fn of(&self, i: usize) -> &[NearHit] {
        self.ranges.get(i).map_or(&[], |&(begin, n)| &self.hits[begin..begin + n])
    }
}

impl SysCtx<'_> {
    /// Entities with a transform around many points at once (one boundary call). Positions are those
    /// at the start of the tick.
    pub fn near(&self, queries: &[NearQuery]) -> Result<Near> {
        self.near_filtered(queries, &[])
    }

    /// Like [`near`](Self::near), only entities that have `C`.
    pub fn near_with<C: Component>(&self, queries: &[NearQuery]) -> Result<Near> {
        self.near_filtered(queries, &[component_id::<C>()?])
    }

    fn near_filtered(&self, queries: &[NearQuery], with: &[sys::VfComponentId]) -> Result<Near> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let near = api.entities_near.ok_or_else(|| Error::not_implemented("entities_near"))?;
        let mut ranges = Vec::with_capacity(queries.len());
        let mut total = 0usize;
        for q in queries {
            ranges.push((total, 0));
            total += q.max as usize;
        }
        let too_many = |_| Error::new(sys::VF_ERR_INVALID_ARG, "near: too many hits asked for");
        let capacity = u32::try_from(total).map_err(too_many)?;
        let mut hits = vec![NearHit::default(); total];
        let mut counts = vec![0u32; queries.len()];
        // SAFETY: `raw` is the live context; `hits` has room for the sum of `max`, `counts` for one
        // number per query; NearHit has the layout of VfNearHit (checked above).
        Error::check(unsafe {
            near(
                self.raw(),
                queries.as_ptr(),
                queries.len() as u32,
                with.as_ptr(),
                with.len() as u32,
                hits.as_mut_ptr().cast(),
                capacity,
                counts.as_mut_ptr(),
            )
        })?;
        for (r, n) in ranges.iter_mut().zip(counts) {
            r.1 = n as usize;
        }
        Ok(Near { hits, ranges })
    }

    /// Live entities with these numbers ([`Persistent`]); NULL: unknown or asleep.
    pub fn by_number(&self, numbers: &[u64]) -> Result<Vec<Entity>> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let find = api.entities_by_number.ok_or_else(|| Error::not_implemented("entities_by_number"))?;
        let mut out = vec![Entity::NULL; numbers.len()];
        // SAFETY: both slices are valid for the call and equally long; Entity is a transparent u64.
        Error::check(unsafe {
            find(self.raw(), numbers.as_ptr(), numbers.len() as u32, out.as_mut_ptr().cast())
        })?;
        Ok(out)
    }
}
