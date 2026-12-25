//! Voxels: the world the engine stores (docs/architecture/04-voxel-world.md).
//!
//! Every call is a batch (golden rule 3): read a box or a list of points, send a list of edits.
//! A system declares its access on the builder: `.voxels()` to read, `.voxels_mut()` to edit.
//! Commands may do both.
//!
//! ```ignore
//! /// Dirt on the floor.
//! pub struct Dirt;
//! impl vf::VoxelChannel for Dirt {
//!     const NAME: &'static str = "mygame:dirt";
//!     const BITS: u32 = 8;
//!     const STORAGE: vf::ChannelStorage = vf::ChannelStorage::Sparse;
//!     const DOC: &'static str = "Dirt on the floor, 0..255.";
//! }
//!
//! // in Game::init:   app.channel::<Dirt>()?;
//! //                  app.system::<()>("mygame:dig", vf::Phase::Tick).voxels_mut().run(dig)?;
//! // in a system:
//! let dirt = vf::voxel::channel::<Dirt>()?;
//! let mut around = [0; 27];
//! ctx.voxels().read_box(area, vf::voxel::BLOCKS, &mut around)?;
//! ctx.voxels_mut().edit(&[vf::VoxelEdit { pos, channel: dirt, value: 3 }])?;
//! ```

use core::marker::PhantomData;
use vf_sys as sys;

use crate::system::{SimTime, SysCtx};
use crate::{Error, Result};

/// Id of a voxel channel. Valid until the module is reloaded: look it up again in every call
/// ([`channel`] is one hash lookup) instead of storing it.
pub type ChannelId = sys::VfChannelId;
/// Numeric id of a voxel state such as `core:log[axis=y]`. Depends on the loaded content: never
/// store it in components or resources, look it up by name ([`state`]).
pub type VoxelState = sys::VfVoxelState;
pub type VoxelEdit = sys::VfVoxelEdit;
pub type VoxelChange = sys::VfVoxelChange;

/// The channel `core:blocks`: voxel states.
pub const BLOCKS: ChannelId = sys::VF_CHANNEL_BLOCKS;
/// The state `core:air`.
pub const AIR: VoxelState = 0;

/// How a channel is stored; a choice about memory, not about behaviour.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum ChannelStorage {
    /// Few different values per chunk.
    Paletted = sys::VF_CHANNEL_STORAGE_PALETTED,
    /// Many different values almost everywhere.
    Dense = sys::VF_CHANNEL_STORAGE_DENSE,
    /// Almost everywhere the default.
    Sparse = sys::VF_CHANNEL_STORAGE_SPARSE,
    /// One bit per voxel.
    Bitset = sys::VF_CHANNEL_STORAGE_BITSET,
}

/// A value per voxel, defined by the game and stored by the engine. Register it with
/// [`App::channel`](crate::App::channel).
pub trait VoxelChannel: 'static {
    /// `"namespace:snake_name"`.
    const NAME: &'static str;
    /// 1, 2, 4, 8, 16 or 32 bits per value.
    const BITS: u32;
    const STORAGE: ChannelStorage;
    /// Derived channels are recomputed instead of saved; they are not part of `world.hash`.
    const DERIVED: bool = false;
    const DEFAULT: u32 = 0;
    /// Shown by `world.stats`.
    const DOC: &'static str = "";
}

fn lookup(registry: &str, name: &str) -> Result<u32> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let find = api
        .registry_lookup
        .ok_or_else(|| Error::not_implemented("registry_lookup (engine older than ABI v0.6)"))?;
    let mut id = 0;
    // SAFETY: valid strings and out-pointer for the call.
    Error::check(unsafe {
        find(crate::engine::engine(), sys::VfStr::from_str(registry), sys::VfStr::from_str(name), &mut id)
    })?;
    Ok(id)
}

/// The id of a registered channel.
pub fn channel<C: VoxelChannel>() -> Result<ChannelId> {
    lookup("channels", C::NAME)
}

/// The id of a voxel state: `"core:granite"`, `"core:log[axis=x]"` (omitted properties take their
/// defaults).
pub fn state(name: &str) -> Result<VoxelState> {
    lookup("voxel_states", name)
}

/// Number of voxels in a box (max exclusive).
pub fn box_volume(b: sys::VfIBox) -> usize {
    let side = |lo: i32, hi: i32| (i64::from(hi) - i64::from(lo)).max(0) as usize;
    side(b.min.x, b.max.x).saturating_mul(side(b.min.y, b.max.y)).saturating_mul(side(b.min.z, b.max.z))
}

/// Result of a ray, see [`Voxels::raycast`].
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct RayHit {
    pub pos: sys::VfIVec3,
    /// The face the ray enters: 0..5 = +X -X +Y -Y +Z -Z, 6 = the ray starts inside the voxel.
    pub face: u8,
}

/// What a state is, see [`info`].
#[derive(Clone, Copy, Debug, Default)]
pub struct VoxelInfo {
    /// `"mygame:stone"`; empty for an unknown state.
    pub kind: crate::StringId,
    pub hardness: f32,
    pub solid: bool,
    pub fluid: bool,
    /// `world.use` switches it: a door, a hatch.
    pub usable: bool,
}

/// What kinds of blocks these states are (one boundary call).
pub fn info(states: &[u32]) -> Result<Vec<VoxelInfo>> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let read = api.voxels_info.ok_or_else(|| Error::not_implemented("voxels_info"))?;
    let mut out = vec![sys::VfVoxelInfo::default(); states.len()];
    // SAFETY: both arrays have the same length and live through the call.
    Error::check(unsafe {
        read(crate::engine::engine(), states.as_ptr(), states.len() as u32, out.as_mut_ptr())
    })?;
    Ok(out
        .iter()
        .map(|v| VoxelInfo {
            kind: crate::StringId(v.kind),
            hardness: v.hardness,
            solid: v.flags & sys::VF_VOXEL_SOLID != 0,
            fluid: v.flags & sys::VF_VOXEL_FLUID != 0,
            usable: v.flags & sys::VF_VOXEL_USE != 0,
        })
        .collect())
}

/// The biomes of the terrain at these voxels (`"forest"`), empty where there is none. Computed from the seed:
/// nothing has to be loaded.
pub fn biomes(at: &[sys::VfIVec3]) -> Result<Vec<crate::StringId>> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let read = api.voxels_biomes.ok_or_else(|| Error::not_implemented("voxels_biomes"))?;
    let mut out = vec![0; at.len()];
    // SAFETY: both arrays have the same length and live through the call.
    Error::check(unsafe { read(crate::engine::engine(), at.as_ptr(), out.as_mut_ptr(), at.len() as u32) })?;
    Ok(out.into_iter().map(crate::StringId).collect())
}

/// Light at a voxel, see [`Voxels::light`].
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(transparent)]
pub struct Light(pub sys::VfLight);

impl Light {
    /// Of the sky by day, 0..=15; 15 under the open sky.
    pub fn sky(self) -> u8 {
        self.0.sky
    }

    /// Of lamps, whatever their colour, 0..=15.
    pub fn lamp(self) -> u8 {
        self.0.r.max(self.0.g).max(self.0.b)
    }

    /// How bright it is at this hour, 0..=15: `daylight` of [`Day`](crate::Day).
    pub fn level(self, daylight: f32) -> f32 {
        (f32::from(self.0.sky) * daylight).max(f32::from(self.lamp()))
    }
}

/// A ray for [`Voxels::raycast`]. `max_dist` is at most 4096.
#[derive(Clone, Copy, Debug)]
pub struct Ray {
    pub origin: sys::VfDVec3,
    pub dir: sys::VfVec3,
    pub max_dist: f32,
}

/// "Not loaded" is an answer, not a failure: the output is filled with defaults.
fn loaded(r: sys::VfResult) -> Result<bool> {
    if r == sys::VF_ERR_NOT_LOADED { Ok(false) } else { Error::check(r).map(|()| true) }
}

fn too_small(need: usize, have: usize) -> Error {
    Error::new(sys::VF_ERR_BUFFER_TOO_SMALL, format!("{need} voxels do not fit into {have} values"))
}

/// Read access to the voxels as of the last sync point ([`SysCtx::voxels`]).
pub struct Voxels<'a> {
    raw: *mut sys::VfSystemCtx,
    _call: PhantomData<&'a ()>,
}

impl Voxels<'_> {
    /// Reads a box (max exclusive) into `out`, x fastest, then z, then y. Returns `false` if a part
    /// of the box is not loaded; that part reads as the channel default.
    pub fn read_box(&self, area: sys::VfIBox, channel: ChannelId, out: &mut [u32]) -> Result<bool> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.voxels_read_box.ok_or_else(|| Error::not_implemented("voxels_read_box"))?;
        if out.len() < box_volume(area) {
            return Err(too_small(box_volume(area), out.len()));
        }
        // SAFETY: `raw` is the live context; `out` is valid for its length, which the engine checks.
        loaded(unsafe { read(self.raw, area, channel, out.as_mut_ptr(), out.len()) })
    }

    /// Reads single voxels: `out[i]` is the value at `pos[i]`. Returns `false` if some of them are
    /// not loaded; those read as the channel default.
    pub fn read_points(&self, channel: ChannelId, pos: &[sys::VfIVec3], out: &mut [u32]) -> Result<bool> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.voxels_read_points.ok_or_else(|| Error::not_implemented("voxels_read_points"))?;
        if out.len() < pos.len() {
            return Err(too_small(pos.len(), out.len()));
        }
        // SAFETY: both slices are valid for `pos.len()` elements (checked above).
        loaded(unsafe { read(self.raw, channel, pos.as_ptr(), out.as_mut_ptr(), pos.len() as u32) })
    }

    /// The light at voxels: `out[i]` at `pos[i]`. Returns `false` if some of them are not loaded; those are
    /// dark. A few microseconds a point: ask for the places in question, not for whole areas.
    pub fn light(&self, pos: &[sys::VfIVec3], out: &mut [Light]) -> Result<bool> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.voxels_light.ok_or_else(|| Error::not_implemented("voxels_light"))?;
        if out.len() < pos.len() {
            return Err(too_small(pos.len(), out.len()));
        }
        // SAFETY: both slices are valid for `pos.len()` elements (checked above); Light is a transparent VfLight.
        loaded(unsafe { read(self.raw, pos.as_ptr(), out.as_mut_ptr().cast(), pos.len() as u32) })
    }

    /// The rain or snow on voxels: `out[i]` at `pos[i]`, nothing under a roof. Returns `false` if some of them
    /// are not loaded; those are dry.
    pub fn weather(&self, pos: &[sys::VfIVec3], out: &mut [sys::VfWeatherAt]) -> Result<bool> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.voxels_weather.ok_or_else(|| Error::not_implemented("voxels_weather"))?;
        if out.len() < pos.len() {
            return Err(too_small(pos.len(), out.len()));
        }
        // SAFETY: both slices are valid for `pos.len()` elements (checked above).
        loaded(unsafe { read(self.raw, pos.as_ptr(), out.as_mut_ptr(), pos.len() as u32) })
    }

    /// The first voxel on each ray that is neither air nor fluid; `None` where nothing is hit.
    /// Chunks that are not loaded count as air.
    pub fn raycast(&self, rays: &[Ray]) -> Result<Vec<Option<RayHit>>> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let cast = api.voxels_raycast.ok_or_else(|| Error::not_implemented("voxels_raycast"))?;
        let n = rays.len();
        let origins: Vec<_> = rays.iter().map(|r| r.origin).collect();
        let dirs: Vec<_> = rays.iter().map(|r| r.dir).collect();
        let dist: Vec<_> = rays.iter().map(|r| r.max_dist).collect();
        let mut pos = vec![sys::VfIVec3::default(); n];
        let (mut face, mut hit) = (vec![0u8; n], vec![0u8; n]);
        // SAFETY: every array has `n` elements and lives through the call.
        Error::check(unsafe {
            cast(
                self.raw,
                origins.as_ptr(),
                dirs.as_ptr(),
                dist.as_ptr(),
                n as u32,
                pos.as_mut_ptr(),
                face.as_mut_ptr(),
                hit.as_mut_ptr(),
            )
        })?;
        Ok((0..n).map(|i| (hit[i] != 0).then_some(RayHit { pos: pos[i], face: face[i] })).collect())
    }
}

/// Edit access to the voxels ([`SysCtx::voxels_mut`]); reads work too.
///
/// In a system the edits apply at the sync point after the phase, in a deterministic order (the
/// last edit of a voxel wins), and edits of voxels that are not loaded are dropped and counted in
/// `world.stats`. In a command they apply at once, and an edit that is not loaded is an error.
pub struct VoxelsMut<'a> {
    read: Voxels<'a>,
}

impl<'a> core::ops::Deref for VoxelsMut<'a> {
    type Target = Voxels<'a>;
    fn deref(&self) -> &Voxels<'a> {
        &self.read
    }
}

impl VoxelsMut<'_> {
    /// Writes single voxels. A bad channel, position or value rejects the whole batch.
    pub fn edit(&mut self, edits: &[VoxelEdit]) -> Result<()> {
        if edits.is_empty() {
            return Ok(());
        }
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let edit = api.voxels_edit.ok_or_else(|| Error::not_implemented("voxels_edit"))?;
        // SAFETY: `raw` is the live context; the engine copies the slice.
        Error::check(unsafe { edit(self.read.raw, edits.as_ptr(), edits.len() as u32) })
    }

    /// Fills a box (max exclusive) with one value.
    pub fn fill_box(&mut self, area: sys::VfIBox, channel: ChannelId, value: u32) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let fill = api.voxels_fill_box.ok_or_else(|| Error::not_implemented("voxels_fill_box"))?;
        // SAFETY: `raw` is the live context, the rest is passed by value.
        Error::check(unsafe { fill(self.read.raw, area, channel, value) })
    }
}

impl SysCtx<'_> {
    /// Reads voxels. A system must declare it with `.voxels()` or `.voxels_mut()` on the builder.
    pub fn voxels(&self) -> Voxels<'_> {
        Voxels { raw: self.raw(), _call: PhantomData }
    }

    /// Edits voxels. A system must declare it with `.voxels_mut()` on the builder.
    pub fn voxels_mut(&mut self) -> VoxelsMut<'_> {
        VoxelsMut { read: Voxels { raw: self.raw(), _call: PhantomData } }
    }
}

/// Called with the changes since the previous run, in batches of up to 4096, ordered by chunk.
/// Several edits of one voxel give one change.
pub type VoxelChangeFn = for<'c> fn(&mut SysCtx<'c>, &[VoxelChange]) -> Result<()>;

pub(crate) unsafe extern "C" fn change_trampoline(
    ctx: *mut sys::VfSystemCtx,
    changes: *const sys::VfVoxelChange,
    count: u32,
    user: *mut core::ffi::c_void,
) -> sys::VfResult {
    // SAFETY: `user` was produced from a `VoxelChangeFn` in `App::on_voxel_change` during this
    // module's init; the engine drops subscriptions before unloading the module.
    let f: VoxelChangeFn = unsafe { core::mem::transmute::<*mut core::ffi::c_void, VoxelChangeFn>(user) };
    if changes.is_null() {
        return sys::VF_ERR_INVALID_ARG;
    }
    // SAFETY: the engine passes `count` changes that stay unchanged during the call.
    let changes = unsafe { core::slice::from_raw_parts(changes, count as usize) };
    crate::game::guard(|| {
        let time = SysCtx::new(ctx, 0, 0.0).resource::<SimTime>().map(|t| (t.tick, t.dt))?;
        f(&mut SysCtx::new(ctx, time.0, time.1), changes)
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn area(min: [i32; 3], max: [i32; 3]) -> sys::VfIBox {
        let v = |p: [i32; 3]| sys::VfIVec3 { x: p[0], y: p[1], z: p[2] };
        sys::VfIBox { min: v(min), max: v(max) }
    }

    #[test]
    fn volume_is_max_exclusive_and_never_negative() {
        assert_eq!(box_volume(area([-1, 0, 0], [1, 3, 4])), 24);
        assert_eq!(box_volume(area([5, 0, 0], [1, 3, 4])), 0);
        assert_eq!(box_volume(area([i32::MIN; 3], [i32::MAX; 3])), usize::MAX);
    }

    #[test]
    fn a_lamp_is_as_bright_at_night() {
        let l = Light(sys::VfLight { sky: 15, r: 7, g: 3, b: 0 });
        assert_eq!((l.level(1.0), l.level(0.0)), (15.0, 7.0));
    }

    #[test]
    fn not_loaded_is_an_answer() {
        assert!(loaded(sys::VF_OK).unwrap());
        assert!(!loaded(sys::VF_ERR_NOT_LOADED).unwrap());
        assert!(loaded(sys::VF_ERR_INVALID_ARG).is_err());
    }
}
