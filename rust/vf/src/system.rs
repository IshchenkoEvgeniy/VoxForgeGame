//! Systems: game logic the engine scheduler calls in tick phases.
//!
//! Systems are declared with the builder [`App::system`](crate::App::system) (ADR-023): the query
//! type `Q` gives the columns and their read/write access, the builder adds filters, declared
//! resources, period and ordering. See [`crate::query`].

use core::ffi::c_void;
use core::marker::PhantomData;
use vf_sys as sys;

use crate::command::Command;
use crate::ecs::{Bundle, Component, Entity};
use crate::query::{Iter, Query};
use crate::schema::Schema;
use crate::{Error, Result};

/// Standard tick phases (docs/architecture/03-ecs-and-simulation.md).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum Phase {
    BeginTick = sys::VF_PHASE_BEGIN_TICK,
    PreTick = sys::VF_PHASE_PRE_TICK,
    Tick = sys::VF_PHASE_TICK,
    PostTick = sys::VF_PHASE_POST_TICK,
    WorldUpdate = sys::VF_PHASE_WORLD_UPDATE,
    EndTick = sys::VF_PHASE_END_TICK,
}

/// A world resource: an engine-owned singleton struct (principle P2 — the game module keeps no
/// state of its own). Register it in [`Game::init`](crate::Game::init) with
/// [`App::resource`](crate::App::resource); read and change it through a system or command context.
///
/// ```ignore
/// #[derive(Clone, Copy, Default, vf::Schema)]
/// #[repr(C)]
/// #[vf(name = "mygame:stats")]
/// pub struct Stats { pub heartbeats: u64 }
/// impl vf::Resource for Stats { const NAME: &'static str = "mygame:stats"; }
/// ```
pub trait Resource: Copy + 'static {
    /// Registry name, `"namespace:snake_name"`.
    const NAME: &'static str;
}

/// Simulation time, maintained by the engine (read-only for games).
pub type SimTime = sys::VfSimTime;
impl Resource for SimTime {
    const NAME: &'static str = sys::VF_RESOURCE_SIM_TIME;
}

/// The time of day, moved by the engine and saved with the world (ADR-081). Read-only for games: set it with
/// the command `world.time.set`, e.g. `ctx.submit_json("world.time.set", r#"{"hour": 7, "on": true}"#)`.
pub type Day = sys::VfDay;

impl Resource for Day {
    const NAME: &'static str = sys::VF_RESOURCE_DAY;
}

/// The weather (ADR-094), moved by the engine and saved with the world. Read-only for games: set it with the
/// command `world.weather.set`. What falls on a place: `ctx.voxels().weather(..)`.
pub type Weather = sys::VfWeather;
impl Resource for Weather {
    const NAME: &'static str = sys::VF_RESOURCE_WEATHER;
}

/// The worlds of the player (ADR-101), for the screens of a menu and for what follows `saves.load`: `opened` is
/// empty if it failed. Not part of the world, so not for its logic.
pub type Saves = sys::VfSaves;
impl Resource for Saves {
    const NAME: &'static str = sys::VF_RESOURCE_SAVES;
}

/// Context of one system (or command) invocation. Valid only during the call.
pub struct SysCtx<'a> {
    raw: *mut sys::VfSystemCtx,
    tick: u64,
    dt: f32,
    _call: PhantomData<&'a mut ()>,
}

impl SysCtx<'_> {
    pub(crate) fn new(raw: *mut sys::VfSystemCtx, tick: u64, dt: f32) -> Self {
        Self { raw, tick, dt, _call: PhantomData }
    }

    pub(crate) fn raw(&self) -> *mut sys::VfSystemCtx {
        self.raw
    }

    /// Current simulation tick (starts at 1).
    pub fn tick(&self) -> u64 {
        self.tick
    }

    /// Fixed tick duration in seconds. Game logic never reads wall-clock time.
    pub fn dt(&self) -> f32 {
        self.dt
    }

    /// Deterministic random number for `stream` (same seed + tick + call order => same value).
    pub fn rng_u64(&mut self, stream: u32) -> u64 {
        match crate::engine::api().and_then(|api| api.ctx_rng_u64) {
            // SAFETY: `raw` is the live context of the current invocation.
            Some(rng) => unsafe { rng(self.raw, stream) },
            None => 0,
        }
    }

    /// Reads a resource.
    pub fn resource<R: Resource>(&self) -> Result<&R> {
        // SAFETY: resource_ptr checked name and size; the engine keeps the data alive and
        // unaliased for the duration of this invocation, which `&self` cannot outlive.
        self.resource_ptr::<R>().map(|p| unsafe { &*p })
    }

    /// Changes a resource. The borrow ends with the invocation (never store the reference).
    pub fn resource_mut<R: Resource>(&mut self) -> Result<&mut R> {
        // SAFETY: as in `resource`; `&mut self` guarantees no other borrow through this context.
        self.resource_ptr::<R>().map(|p| unsafe { &mut *p })
    }

    fn resource_ptr<R: Resource>(&self) -> Result<*mut R> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let find = api.resource_find.ok_or_else(|| Error::not_implemented("resource_find"))?;
        let get = api.resource_get.ok_or_else(|| Error::not_implemented("resource_get"))?;
        let mut id = 0;
        // SAFETY: valid strings and out-pointer for the call.
        Error::check(unsafe {
            find(crate::engine::engine(), sys::VfStr::from_str(R::NAME), size_of::<R>() as u32, &mut id)
        })?;
        let mut ptr: *mut c_void = core::ptr::null_mut();
        // SAFETY: `raw` is the live context; `ptr` is a valid out-pointer.
        Error::check(unsafe { get(self.raw, id, &mut ptr) })?;
        if ptr.is_null() || !(ptr as usize).is_multiple_of(align_of::<R>()) {
            return Err(Error::new(
                sys::VF_ERR_SCHEMA_MISMATCH,
                format!("resource '{}' is misaligned", R::NAME),
            ));
        }
        Ok(ptr.cast::<R>())
    }

    // ---- events ----

    /// Sends events (one boundary call per batch). In a system they are merged after the phase
    /// in a deterministic order; readers see them in their next run. Entity fields may hold ids
    /// just returned by [`spawn`](Self::spawn) in this call: the engine swaps in the real ids.
    pub fn send<E: crate::Event>(&mut self, events: &[E]) -> Result<()> {
        if events.is_empty() {
            return Ok(());
        }
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let send = api.events_send.ok_or_else(|| Error::not_implemented("events_send"))?;
        let id = crate::event::event_id::<E>()?;
        // SAFETY: `events` is a valid slice of plain-data values for the call.
        Error::check(unsafe { send(self.raw, id, events.as_ptr().cast(), events.len() as u32) })
    }

    /// Events of type `E` merged since this system's previous run, oldest first (in a command:
    /// all retained events). In a query system every call of the run sees the same events, so
    /// read them in a system without a query (`Q = ()`) unless that is what you want.
    pub fn events<E: crate::Event>(&self) -> Result<&[E]> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.events_read.ok_or_else(|| Error::not_implemented("events_read"))?;
        let id = crate::event::event_id::<E>()?;
        let mut ptr: *const c_void = core::ptr::null();
        let mut n = 0u32;
        // SAFETY: `raw` is the live context; valid out-pointers.
        Error::check(unsafe { read(self.raw, id, &mut ptr, &mut n) })?;
        if n == 0 {
            return Ok(&[]);
        }
        if ptr.is_null() || !(ptr as usize).is_multiple_of(align_of::<E>()) {
            return Err(Error::new(
                sys::VF_ERR_SCHEMA_MISMATCH,
                format!("event '{}' data is misaligned", E::NAME),
            ));
        }
        // SAFETY: event_find checked the size; the engine keeps the data unchanged during the
        // invocation, which `&self` cannot outlive.
        Ok(unsafe { core::slice::from_raw_parts(ptr.cast::<E>(), n as usize) })
    }

    // ---- entities (one boundary call per batch) ----

    /// Creates one entity per row of the column tuple, e.g. `ctx.spawn((&pos[..], &vel[..]))`.
    /// In a system the changes apply at the sync point after the phase and the returned ids are
    /// provisional until then (see [`Entity`]); in a command they apply at once.
    pub fn spawn<B: Bundle>(&mut self, bundle: B) -> Result<Vec<Entity>> {
        let mut ids = [0; crate::ecs::MAX_BUNDLE];
        let mut data = [core::ptr::null(); crate::ecs::MAX_BUNDLE];
        let (_, len) = bundle.columns(&mut ids, &mut data)?;
        let mut out = vec![Entity::NULL; len];
        crate::ecs::spawn_into(self.raw, &bundle, &mut out)?;
        Ok(out)
    }

    /// Like [`spawn`](Self::spawn) without allocating: `out.len()` entities are created (with `()`
    /// as the bundle, `out.len()` empty entities).
    pub fn spawn_into<B: Bundle>(&mut self, bundle: B, out: &mut [Entity]) -> Result<()> {
        crate::ecs::spawn_into(self.raw, &bundle, out)
    }

    /// Destroys entities. Already dead ones are ignored.
    pub fn destroy(&mut self, entities: &[Entity]) -> Result<()> {
        crate::ecs::destroy(self.raw, entities)
    }

    /// Adds or overwrites component `C` on each entity (`values[i]` goes to `entities[i]`).
    pub fn set<C: Component>(&mut self, entities: &[Entity], values: &[C]) -> Result<()> {
        crate::ecs::set(self.raw, entities, values)
    }

    /// Removes component `C` from each entity (no-op where it is absent).
    pub fn remove<C: Component>(&mut self, entities: &[Entity]) -> Result<()> {
        crate::ecs::remove::<C>(self.raw, entities)
    }

    /// Reads `C` of each entity as of the last sync point. Dead entities and entities without `C`
    /// give `present[i] == false` (and a zeroed `out[i]`). A system must declare `C`: a column of
    /// its query or `.lookup::<C>()` on the builder (tags need no declaration).
    pub fn get_into<C: Component>(
        &self,
        entities: &[Entity],
        out: &mut [C],
        present: &mut [bool],
    ) -> Result<()> {
        crate::ecs::get_into(self.raw, entities, out, present)
    }

    /// Allocating form of [`get_into`](Self::get_into).
    pub fn get<C: Component>(&self, entities: &[Entity]) -> Result<Vec<Option<C>>> {
        let mut out: Vec<C> = Vec::with_capacity(entities.len());
        let mut present = vec![false; entities.len()];
        // SAFETY: C is a schema'd plain-data struct: all-zero bytes are a valid value of every
        // field type the engine supports, and get_into overwrites every element anyway.
        unsafe {
            core::ptr::write_bytes(out.as_mut_ptr(), 0, entities.len());
            out.set_len(entities.len());
        }
        self.get_into(entities, &mut out, &mut present)?;
        Ok(out.into_iter().zip(present).map(|(v, p)| p.then_some(v)).collect())
    }

    /// Queues a command; the engine applies it at the start of the next tick (and journals it).
    pub fn submit<C: Command + Schema>(&mut self, cmd: &C) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let submit = api.command_submit.ok_or_else(|| Error::not_implemented("command_submit"))?;
        // SAFETY: `cmd` matches the schema registered under C::NAME; the engine copies it.
        Error::check(unsafe {
            submit(crate::engine::engine(), sys::VfStr::from_str(C::NAME), (cmd as *const C).cast())
        })
    }

    /// Queues an engine command by name with JSON arguments, e.g. `world.interest.set`. Applied and
    /// journaled like [`submit`](Self::submit). For rare calls, not per entity.
    pub fn submit_json(&mut self, name: &str, args_json: &str) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let submit = api.command_submit_json.ok_or_else(|| Error::not_implemented("command_submit_json"))?;
        // SAFETY: the engine copies both strings before it returns.
        Error::check(unsafe {
            submit(crate::engine::engine(), sys::VfStr::from_str(name), sys::VfStr::from_str(args_json))
        })
    }
}

/// A system function over query `Q`. Called once per matching table (or row slice); for `Q = ()`
/// once per tick. Returning `Err` logs the error; panicking disables the system until reload.
pub type SystemFn<Q> = for<'c, 'i> fn(&mut SysCtx<'c>, Iter<'i, Q>) -> Result<()>;

pub(crate) unsafe extern "C" fn system_trampoline<Q: Query>(
    ctx: *mut sys::VfSystemCtx,
    iter: *const sys::VfIter,
    user: *mut c_void,
) -> sys::VfResult {
    // SAFETY: `user` was produced from a `SystemFn<Q>` in `SystemBuilder::run` during this module's
    // init; the engine drops all registrations before unloading the module, so the code is loaded.
    let f: SystemFn<Q> = unsafe { core::mem::transmute::<*mut c_void, SystemFn<Q>>(user) };
    // SAFETY: the engine passes a valid iterator for the duration of the call.
    let Some(iter) = (unsafe { iter.as_ref() }) else {
        return sys::VF_ERR_INVALID_ARG;
    };
    if iter.count > 0 && iter.column_count as usize != Q::LEN {
        return sys::VF_ERR_SCHEMA_MISMATCH; // registration and query disagree: never fetch blindly
    }
    // SAFETY: the iterator has Q::LEN columns (checked above) laid out as Q's terms were registered.
    let rows = unsafe { Iter::<Q>::new(iter) };
    crate::game::guard(|| f(&mut SysCtx::new(ctx, iter.tick, iter.dt), rows))
}
