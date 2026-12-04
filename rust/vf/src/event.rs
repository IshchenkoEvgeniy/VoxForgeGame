//! Typed events (docs/architecture/03-ecs-and-simulation.md, "События"; ADR-028).
//!
//! An event is a POD schema with a registry name. Systems send events with
//! [`SysCtx::send`](crate::SysCtx::send); the engine merges them after the phase in a
//! deterministic order. A system reads with [`SysCtx::events`](crate::SysCtx::events) the events
//! merged since its previous run, so it sees each event once: events of earlier phases of the
//! same tick and of the previous tick (events live two ticks). Systems that run less often than
//! every other tick miss older events: keep such state in components or resources instead.

use vf_sys as sys;

use crate::schema::Schema;
use crate::{Error, Result};

/// An event type: `#[derive(Clone, Copy, vf::Schema)] #[repr(C)]` plus a registry name.
///
/// ```ignore
/// #[derive(Clone, Copy, Default, vf::Schema)]
/// #[repr(C)]
/// #[vf(name = "mygame:starving")]
/// pub struct Starving { pub who: vf::Entity, pub hunger: f32 }
/// impl vf::Event for Starving { const NAME: &'static str = "mygame:starving"; }
/// ```
pub trait Event: Schema {
    /// Registry name, `"namespace:snake_name"`; must equal the schema name.
    const NAME: &'static str;
}

/// Looks up the engine id of an event type (a hash lookup in the engine).
pub(crate) fn event_id<E: Event>() -> Result<sys::VfEventId> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let find =
        api.event_find.ok_or_else(|| Error::not_implemented("event_find (engine older than ABI v0.5)"))?;
    let mut id = 0;
    // SAFETY: valid string and out-pointer for the call.
    Error::check(unsafe {
        find(crate::engine::engine(), sys::VfStr::from_str(E::NAME), size_of::<E>() as u32, &mut id)
    })?;
    Ok(id)
}
