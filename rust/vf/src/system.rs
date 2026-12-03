//! Systems: game logic the engine scheduler calls in tick phases.
//!
//! ABI v0.1 supports systems without component terms (called once per matching tick). Component
//! queries (`Iter<(Write<A>, Read<B>)>`) and the `#[system]` macro arrive in roadmap phase 2.

use core::ffi::c_void;
use vf_sys as sys;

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

/// Context of one system invocation. Valid only during the call.
pub struct SysCtx<'a> {
    raw: *mut sys::VfSystemCtx,
    iter: &'a sys::VfIter,
}

impl SysCtx<'_> {
    /// Current simulation tick (starts at 1).
    pub fn tick(&self) -> u64 {
        self.iter.tick
    }

    /// Fixed tick duration in seconds. Game logic never reads wall-clock time.
    pub fn dt(&self) -> f32 {
        self.iter.dt
    }

    /// Deterministic random number for `stream` (same seed + tick + call order => same value).
    pub fn rng_u64(&mut self, stream: u32) -> u64 {
        match crate::engine::api().and_then(|api| api.ctx_rng_u64) {
            // SAFETY: `raw` is the live context of the current invocation.
            Some(rng) => unsafe { rng(self.raw, stream) },
            None => 0,
        }
    }
}

pub(crate) type SystemFn = fn(&mut SysCtx);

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
    crate::game::guard(|| {
        let mut sys_ctx = SysCtx { raw: ctx, iter };
        f(&mut sys_ctx);
        Ok(())
    })
}
