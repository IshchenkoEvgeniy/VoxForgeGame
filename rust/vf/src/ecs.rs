//! Entities and components (docs/architecture/03-ecs-and-simulation.md).
//!
//! Components are plain `#[repr(C)]` structs with a schema; the engine stores them (P2: the game
//! module keeps no state). Every call here is a batch: one boundary crossing per call, never per
//! entity (golden rule 3).
//!
//! ```ignore
//! /// Where an agent stands.
//! #[derive(Clone, Copy, Default, vf::Schema)]
//! #[repr(C)]
//! #[vf(name = "mygame:position")]
//! pub struct Position { pub x: f32, pub y: f32, pub z: f32 }
//! impl vf::Component for Position { const NAME: &'static str = "mygame:position"; }
//!
//! // in Game::init:            app.component::<Position>()?;
//! // in a system or command:   let ids = ctx.spawn((&positions[..], &velocities[..]))?;
//! ```

use core::ffi::c_void;
use vf_sys as sys;

use crate::schema::{FieldType, Schema};
use crate::{Error, Result};

/// Handle of an entity: 32-bit index + generation. Safe to store in components: a handle of a
/// destroyed entity is recognised as dead, it never aliases a new one.
///
/// Inside a system, entities returned by `spawn` are *provisional* until the sync point after the
/// phase: use them in later calls of the same phase and in component fields — the engine swaps in
/// the real ids — but do not keep them anywhere else.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash, PartialOrd, Ord)]
#[repr(transparent)]
pub struct Entity(pub u64);

impl Entity {
    /// No entity.
    pub const NULL: Entity = Entity(0);
    const PROVISIONAL_BIT: u64 = 1 << 63;

    pub fn is_null(self) -> bool {
        self.0 == 0
    }

    /// True for a handle returned by `spawn` inside a system, before the phase's sync point.
    pub fn is_provisional(self) -> bool {
        self.0 & Self::PROVISIONAL_BIT != 0
    }
}

// SAFETY: Entity is #[repr(transparent)] over u64, which is the representation of VF_FIELD_ENTITY.
unsafe impl FieldType for Entity {
    const KIND: u32 = sys::VF_FIELD_ENTITY;
}

/// A component type: a schema'd struct registered with [`App::component`](crate::App::component).
/// A struct without fields (`struct Hungry {}`) is a tag: presence only, no storage.
pub trait Component: Schema {
    /// Registry name, `"namespace:snake_name"`; must equal the schema name.
    const NAME: &'static str;
}

/// Looks up the engine id of a component (cheap hash lookup in the engine).
pub(crate) fn component_id<C: Component>() -> Result<sys::VfComponentId> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let find = api.component_find.ok_or_else(|| Error::not_implemented("component_find"))?;
    let mut id = 0;
    // SAFETY: valid string and out-pointer for the call.
    Error::check(unsafe {
        find(crate::engine::engine(), sys::VfStr::from_str(C::NAME), size_of::<C>() as u32, &mut id)
    })?;
    Ok(id)
}

/// Most components one `spawn` call can attach.
pub const MAX_BUNDLE: usize = 8;

/// Column data for [`SysCtx::spawn`](crate::SysCtx::spawn): a tuple of equally long slices, one
/// per component, e.g. `(&positions[..], &velocities[..])`.
pub trait Bundle {
    /// Fills component ids and column pointers; returns (component count, entity count).
    #[doc(hidden)]
    fn columns(
        &self,
        ids: &mut [sys::VfComponentId; MAX_BUNDLE],
        data: &mut [*const c_void; MAX_BUNDLE],
    ) -> Result<(u32, usize)>;
}

impl Bundle for () {
    fn columns(
        &self,
        _ids: &mut [sys::VfComponentId; MAX_BUNDLE],
        _data: &mut [*const c_void; MAX_BUNDLE],
    ) -> Result<(u32, usize)> {
        Ok((0, 0))
    }
}

macro_rules! bundle_tuple {
    ($($t:ident $i:tt),+) => {
        impl<'a, $($t: Component),+> Bundle for ($(&'a [$t],)+) {
            fn columns(
                &self,
                ids: &mut [sys::VfComponentId; MAX_BUNDLE],
                data: &mut [*const c_void; MAX_BUNDLE],
            ) -> Result<(u32, usize)> {
                let len = self.0.len();
                let mut n = 0u32;
                $(
                    if self.$i.len() != len {
                        return Err(Error::new(sys::VF_ERR_INVALID_ARG, format!(
                            "spawn: column '{}' has {} values, the first column has {len}",
                            $t::NAME, self.$i.len()
                        )));
                    }
                    ids[$i] = component_id::<$t>()?;
                    data[$i] = self.$i.as_ptr().cast();
                    n += 1;
                )+
                Ok((n, len))
            }
        }
    };
}
bundle_tuple!(A 0);
bundle_tuple!(A 0, B 1);
bundle_tuple!(A 0, B 1, C 2);
bundle_tuple!(A 0, B 1, C 2, D 3);
bundle_tuple!(A 0, B 1, C 2, D 3, E 4);
bundle_tuple!(A 0, B 1, C 2, D 3, E 4, F 5);
bundle_tuple!(A 0, B 1, C 2, D 3, E 4, F 5, G 6);
bundle_tuple!(A 0, B 1, C 2, D 3, E 4, F 5, G 6, H 7);

/// Entity operations shared by system and command contexts. Implemented on [`SysCtx`](crate::SysCtx).
pub(crate) fn spawn_into<B: Bundle>(
    ctx: *mut sys::VfSystemCtx,
    bundle: &B,
    out: &mut [Entity],
) -> Result<()> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let spawn = api.entities_spawn.ok_or_else(|| Error::not_implemented("entities_spawn"))?;
    let mut ids = [0; MAX_BUNDLE];
    let mut data = [core::ptr::null(); MAX_BUNDLE];
    let (count, len) = bundle.columns(&mut ids, &mut data)?;
    if count > 0 && out.len() != len {
        return Err(Error::new(
            sys::VF_ERR_INVALID_ARG,
            format!("spawn: output has room for {} entities, columns have {len}", out.len()),
        ));
    }
    let n = u32::try_from(out.len())
        .map_err(|_| Error::new(sys::VF_ERR_INVALID_ARG, "spawn: too many entities"))?;
    // SAFETY: `ids`/`data` hold `count` valid entries, each column has `n` values of the component
    // whose size the engine checked in component_find; `out` has room for `n` handles.
    Error::check(unsafe { spawn(ctx, ids.as_ptr(), count, data.as_ptr(), n, out.as_mut_ptr().cast()) })
}

pub(crate) fn destroy(ctx: *mut sys::VfSystemCtx, entities: &[Entity]) -> Result<()> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let f = api.entities_destroy.ok_or_else(|| Error::not_implemented("entities_destroy"))?;
    // SAFETY: the slice is valid for the call; Entity is repr(transparent) over u64.
    Error::check(unsafe { f(ctx, entities.as_ptr().cast(), len_u32(entities.len())?) })
}

pub(crate) fn set<C: Component>(ctx: *mut sys::VfSystemCtx, entities: &[Entity], values: &[C]) -> Result<()> {
    if entities.len() != values.len() {
        return Err(Error::new(
            sys::VF_ERR_INVALID_ARG,
            format!("set '{}': {} entities but {} values", C::NAME, entities.len(), values.len()),
        ));
    }
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let f = api.components_set.ok_or_else(|| Error::not_implemented("components_set"))?;
    let id = component_id::<C>()?;
    // SAFETY: both slices are valid for the call and have the same length; the engine copies.
    Error::check(unsafe {
        f(ctx, id, entities.as_ptr().cast(), values.as_ptr().cast(), len_u32(entities.len())?)
    })
}

pub(crate) fn remove<C: Component>(ctx: *mut sys::VfSystemCtx, entities: &[Entity]) -> Result<()> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let f = api.components_remove.ok_or_else(|| Error::not_implemented("components_remove"))?;
    let id = component_id::<C>()?;
    // SAFETY: the slice is valid for the call.
    Error::check(unsafe { f(ctx, id, entities.as_ptr().cast(), len_u32(entities.len())?) })
}

pub(crate) fn get_into<C: Component>(
    ctx: *mut sys::VfSystemCtx,
    entities: &[Entity],
    out: &mut [C],
    present: &mut [bool],
) -> Result<()> {
    if out.len() != entities.len() || present.len() != entities.len() {
        return Err(Error::new(
            sys::VF_ERR_INVALID_ARG,
            format!("get '{}': entities, out and present must have the same length", C::NAME),
        ));
    }
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let f = api.components_get.ok_or_else(|| Error::not_implemented("components_get"))?;
    let id = component_id::<C>()?;
    // SAFETY: the engine writes `n` values of C (all-zero bytes for absent ones, a valid value of
    // every schema field type) and `n` bytes of 0/1 into `present` (valid bool values).
    Error::check(unsafe {
        f(
            ctx,
            id,
            entities.as_ptr().cast(),
            out.as_mut_ptr().cast(),
            present.as_mut_ptr().cast(),
            len_u32(entities.len())?,
        )
    })
}

fn len_u32(n: usize) -> Result<u32> {
    u32::try_from(n).map_err(|_| Error::new(sys::VF_ERR_INVALID_ARG, "batch is too large"))
}
