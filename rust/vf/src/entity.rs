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

/// Moves the transform every tick after the systems of `Phase::Tick`: through everything, or along what
/// it meets with a [`Body`].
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

/// Which parts and colours of its model the entity shows: options of parts ("hair/braids") and colours of
/// the palette ("hair", its shades follow). Without it the model looks as in its file.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, vf::Schema)]
#[repr(C)]
#[vf(name = "core:variant")]
pub struct Variant {
    pub show: [StringId; vf_sys::VF_VARIANT_SHOW],
    /// Colours to replace.
    pub slot: [StringId; vf_sys::VF_VARIANT_TINTS],
    /// 0xRRGGBB, by the index of `slot`.
    pub rgb: [u32; vf_sys::VF_VARIANT_TINTS],
}
engine_component!(Variant, VfVariant, VF_COMPONENT_VARIANT);

impl Variant {
    /// Shows the parts of an option. False: all places are taken.
    pub fn show(&mut self, option: StringId) -> bool {
        let free = self.show.iter_mut().find(|s| s.is_empty() || **s == option);
        free.map(|s| *s = option).is_some()
    }

    /// Replaces a colour of the palette and its shades. False: all places are taken.
    pub fn tint(&mut self, slot: StringId, rgb: u32) -> bool {
        let Some(i) = self.slot.iter().position(|s| s.is_empty() || *s == slot) else {
            return false;
        };
        (self.slot[i], self.rgb[i]) = (slot, rgb);
        true
    }
}

/// A colour over the whole entity: the flash of a blow, frost. For the picture only; write it anew as it fades.
#[derive(Clone, Copy, Debug, Default, PartialEq, vf::Schema)]
#[repr(C)]
#[vf(name = "core:tint")]
pub struct Tint {
    /// 0xRRGGBB.
    pub rgb: u32,
    /// 0: none, 1: nothing of its own colours is left.
    pub amount: f32,
}
engine_component!(Tint, VfTint, VF_COMPONENT_TINT);

/// The camera that follows the entity trembles: a blow, a blast nearby. For the picture only: where the entity
/// looks and what it aims at stay. Write it anew as it fades.
#[derive(Clone, Copy, Debug, Default, PartialEq, vf::Schema)]
#[repr(C)]
#[vf(name = "core:shake")]
pub struct Shake {
    /// 0: none, 1: as much as one can stand.
    pub amount: f32,
}
engine_component!(Shake, VfShake, VF_COMPONENT_SHAKE);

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

/// A second clip over that of [`Anim`]: a blow while the legs run on. Only what the clip has keys for is taken
/// from it; an empty clip fades out. The game writes the same fields as of [`Anim`], and `bone` and `turn`.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:anim_over")]
pub struct AnimOver {
    pub clip: StringId,
    pub speed: f32,
    pub fade: f32,
    pub restart: u32,
    pub playing: StringId,
    pub time: f32,
    pub from: StringId,
    pub from_time: f32,
    pub blend: f32,
    pub finished: u32,
    /// The bone that `turn` turns, also without a clip.
    pub bone: StringId,
    /// Degrees added to its turn: an archer who aims up.
    pub turn: Vec3,
    pub turned: Vec3,
    pub turned_before: Vec3,
}
engine_component!(AnimOver, VfAnimOver, VF_COMPONENT_ANIM_OVER);

impl Default for AnimOver {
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
            bone: StringId::EMPTY,
            turn: Vec3::default(),
            turned: Vec3::default(),
            turned_before: Vec3::default(),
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

/// An upright box that collides with voxels: gravity, sliding along walls, steps, ladders. Moves the
/// [`Transform`] by the [`Velocity`] and stops the velocity at what it hits.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:body")]
pub struct Body {
    pub width: f32,
    pub height: f32,
    /// Height it walks up without a jump.
    pub step: f32,
    /// Metres per second squared.
    pub gravity: f32,
    /// Fastest way down at a ladder, m/s; 0: does not climb.
    pub climb: f32,
    /// Kept by the engine, see [`on_ground`](Self::on_ground) and the others.
    pub flags: u32,
    /// Speed it hit the ground with in this tick, 0 otherwise. Kept by the engine.
    pub landed: f32,
}
engine_component!(Body, VfBody, VF_COMPONENT_BODY);

impl Default for Body {
    fn default() -> Self {
        Self { width: 0.6, height: 1.8, step: 0.6, gravity: 24.0, climb: 3.0, flags: 0, landed: 0.0 }
    }
}

impl Body {
    pub fn on_ground(&self) -> bool {
        self.flags & sys::VF_BODY_GROUND != 0
    }
    /// Something stopped it sideways in the last tick.
    pub fn at_wall(&self) -> bool {
        self.flags & sys::VF_BODY_WALL != 0
    }
    pub fn at_ladder(&self) -> bool {
        self.flags & sys::VF_BODY_CLIMB != 0
    }
    pub fn in_fluid(&self) -> bool {
        self.flags & sys::VF_BODY_FLUID != 0
    }
    /// The game asks for it: the body does not walk off an edge higher than `step` (sneaking).
    pub fn set_careful(&mut self, on: bool) {
        if on {
            self.flags |= sys::VF_BODY_CAREFUL;
        } else {
            self.flags &= !sys::VF_BODY_CAREFUL;
        }
    }
    /// Its chunk is not loaded: it does not move.
    pub fn waiting(&self) -> bool {
        self.flags & sys::VF_BODY_WAITING != 0
    }
}

/// Where somebody looks: for the camera (`view.world {follow}`) and rays. The game turns it.
#[derive(Clone, Copy, Debug, vf::Schema)]
#[repr(C)]
#[vf(name = "core:look")]
pub struct Look {
    /// Degrees; 0 looks to +Z, 90 to +X.
    pub yaw: f32,
    /// Degrees, up is positive.
    pub pitch: f32,
    /// Metres above the feet.
    pub eye: f32,
}
engine_component!(Look, VfLook, VF_COMPONENT_LOOK);

/// Hands of the first person: drawn instead of `of` while the camera looks out of its eyes. The origin
/// of the model is the eye, +Z looks ahead. Needs a [`ModelRef`], no [`Transform`].
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:view_model")]
pub struct ViewModel {
    pub of: Entity,
}
engine_component!(ViewModel, VfViewModel, VF_COMPONENT_VIEW_MODEL);

/// A block marked for the player whom the camera follows: a frame around it, and cracks.
#[derive(Clone, Copy, Debug, Default, vf::Schema)]
#[repr(C)]
#[vf(name = "core:mark")]
pub struct Mark {
    pub voxel: vf::IVec3,
    /// 0: nothing is marked.
    pub on: u32,
    /// 0: none, 1: about to break.
    pub cracks: f32,
}
engine_component!(Mark, VfMark, VF_COMPONENT_MARK);

impl Default for Look {
    fn default() -> Self {
        Self { yaw: 0.0, pitch: 0.0, eye: 1.6 }
    }
}

impl Look {
    /// The ray from the eye of somebody who stands at `at`.
    pub fn ray(&self, who: Entity, at: &Transform, max: f32) -> RayQuery {
        let (y, p) = (self.yaw.to_radians(), self.pitch.to_radians());
        let mut origin = at.pos;
        origin.y += f64::from(self.eye);
        RayQuery {
            origin,
            dir: Vec3 { x: y.sin() * p.cos(), y: p.sin(), z: y.cos() * p.cos() },
            max,
            ignore: who.0,
            flags: sys::VF_RAY_BLOCKS | sys::VF_RAY_ENTITIES,
            pad: 0,
        }
    }
}

/// Flags of a [`RayQuery`]: what the ray meets.
pub const RAY_BLOCKS: u32 = sys::VF_RAY_BLOCKS;
pub const RAY_ENTITIES: u32 = sys::VF_RAY_ENTITIES;

/// A point of the model of an entity for [`SysCtx::points`]: metres from the end of `bone`, or from the origin
/// of the model, in the axes of the model at rest.
#[derive(Clone, Copy, Debug, Default)]
pub struct PointQuery {
    pub entity: Entity,
    pub bone: StringId,
    pub offset: Vec3,
}

/// A ray of [`SysCtx::rays`]; `max` up to 256 m.
pub type RayQuery = sys::VfRayQuery;

/// What a ray met first. The face is +X -X +Y -Y +Z -Z, 6: the ray starts inside.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum RayHit {
    None,
    Block { voxel: vf::IVec3, state: u32, face: u32, distance: f32 },
    Entity { entity: Entity, face: u32, distance: f32 },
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

    /// The first thing along each ray (one boundary call): blocks by their real shape, entities by
    /// their [`Body`], as they stood at the start of the tick. The system must declare `.voxels()`.
    pub fn rays(&self, queries: &[RayQuery]) -> Result<Vec<RayHit>> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let cast = api.rays_cast.ok_or_else(|| Error::not_implemented("rays_cast"))?;
        let mut hits = vec![sys::VfRayHit::default(); queries.len()];
        // SAFETY: `raw` is the live context; both slices are equally long and valid for the call.
        Error::check(unsafe { cast(self.raw(), queries.as_ptr(), queries.len() as u32, hits.as_mut_ptr()) })?;
        Ok(hits
            .iter()
            .map(|h| match h.kind {
                sys::VF_RAY_HIT_BLOCK => {
                    RayHit::Block { voxel: h.voxel, state: h.state, face: h.face, distance: h.distance }
                }
                sys::VF_RAY_HIT_ENTITY => {
                    RayHit::Entity { entity: Entity(h.entity), face: h.face, distance: h.distance }
                }
                _ => RayHit::None,
            })
            .collect())
    }

    /// Where points of models are after the last tick, as clips and holders put them: the tip of a sword in a
    /// hand (one boundary call). `None`: no such entity, model or bone. The system must declare
    /// [`Transform`], [`ModelRef`], [`Anim`], [`AnimOver`] and [`Attach`].
    pub fn points(&self, queries: &[PointQuery]) -> Result<Vec<Option<DVec3>>> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let points = api.entities_points.ok_or_else(|| Error::not_implemented("entities_points"))?;
        let asked: Vec<_> = queries
            .iter()
            .map(|q| sys::VfPointQuery { entity: q.entity.0, bone: q.bone.0, offset: q.offset })
            .collect();
        let mut out = vec![DVec3::default(); asked.len()];
        let mut found = vec![0u8; asked.len()];
        // SAFETY: `raw` is the live context; the three arrays are equally long and valid for the call.
        Error::check(unsafe {
            points(self.raw(), asked.as_ptr(), asked.len() as u32, out.as_mut_ptr(), found.as_mut_ptr())
        })?;
        Ok(out.into_iter().zip(found).map(|(p, f)| (f != 0).then_some(p)).collect())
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
