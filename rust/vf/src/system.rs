//! Systems: game logic the engine scheduler calls in tick phases.
//!
//! ABI v0.2 supports systems without component terms (called once per matching tick). Component
//! queries (`Iter<(Write<A>, Read<B>)>`) and the `#[system]` macro arrive in roadmap phase 2.

use core::ffi::c_void;
use core::marker::PhantomData;
use vf_sys as sys;

use crate::command::Command;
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
/// #[vf(name = "colony:stats")]
/// pub struct Stats { pub heartbeats: u64 }
/// impl vf::Resource for Stats { const NAME: &'static str = "colony:stats"; }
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

    /// Queues a command; the engine applies it at the start of the next tick (and journals it).
    pub fn submit<C: Command + Schema>(&mut self, cmd: &C) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let submit = api.command_submit.ok_or_else(|| Error::not_implemented("command_submit"))?;
        // SAFETY: `cmd` matches the schema registered under C::NAME; the engine copies it.
        Error::check(unsafe {
            submit(crate::engine::engine(), sys::VfStr::from_str(C::NAME), (cmd as *const C).cast())
        })
    }
}

/// A system function. Returning `Err` logs the error; panicking disables the system.
pub type SystemFn = fn(&mut SysCtx) -> Result<()>;

pub(crate) unsafe extern "C" fn system_trampoline(
    ctx: *mut sys::VfSystemCtx,
    iter: *const sys::VfIter,
    user: *mut c_void,
) -> sys::VfResult {
    // SAFETY: `user` was produced from a `SystemFn` in `App::system` during this module's init; the
    // engine drops all registrations before unloading the module, so the code is still loaded.
    let f: SystemFn = unsafe { core::mem::transmute::<*mut c_void, SystemFn>(user) };
    // SAFETY: the engine passes a valid iterator for the duration of the call.
    let Some(iter) = (unsafe { iter.as_ref() }) else {
        return sys::VF_ERR_INVALID_ARG;
    };
    crate::game::guard(|| f(&mut SysCtx::new(ctx, iter.tick, iter.dt)))
}
