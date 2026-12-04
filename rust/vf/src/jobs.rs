//! The engine job pool from Rust (docs/architecture/07-threading-memory.md). Games never start
//! their own threads (no `std::thread`, rayon or tokio): parallel work goes through here.
//!
//! Systems already run in parallel on their own: the scheduler splits tables into tasks of
//! `grain` rows and runs non-conflicting systems together. Use [`parallel_for`] only for extra
//! data parallelism inside one call, and [`spawn`] for background work outside the tick.

use core::ffi::c_void;
use core::ops::Range;
use core::sync::atomic::{AtomicBool, Ordering};
use std::panic::{AssertUnwindSafe, catch_unwind};
use vf_sys as sys;

use crate::system::SysCtx;
use crate::{Error, Result};

/// Priority class of a background job.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u32)]
pub enum Priority {
    Critical = sys::VF_PRIORITY_CRITICAL,
    High = sys::VF_PRIORITY_HIGH,
    Normal = sys::VF_PRIORITY_NORMAL,
    Low = sys::VF_PRIORITY_LOW,
    Idle = sys::VF_PRIORITY_IDLE,
}

struct Shared<'f, F> {
    f: &'f F,
    panicked: AtomicBool,
}

unsafe extern "C" fn range_trampoline<F: Fn(Range<u32>) + Sync>(begin: u32, end: u32, user: *mut c_void) {
    // SAFETY: `user` points to the `Shared` on the stack of `parallel_for`, which blocks until
    // every chunk returned.
    let shared = unsafe { &*user.cast::<Shared<'_, F>>() };
    if shared.panicked.load(Ordering::Relaxed) {
        return;
    }
    if catch_unwind(AssertUnwindSafe(|| (shared.f)(begin..end))).is_err() {
        shared.panicked.store(true, Ordering::Relaxed); // never unwind into the engine
    }
}

/// Runs `f` over `0..count` in chunks of `grain` indices (0 = 1) on the engine pool and returns
/// when every chunk is done. Chunks run on any thread in any order, so `f` must write only data
/// of its own range (results that depend on chunk order break determinism). `ctx` is borrowed
/// for the duration: the closure cannot use it (the context is not thread-safe).
///
/// A panic in a chunk is re-raised here after all chunks finished, which disables the system.
pub fn parallel_for<F: Fn(Range<u32>) + Sync>(
    ctx: &mut SysCtx<'_>,
    count: u32,
    grain: u32,
    f: F,
) -> Result<()> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let run = api.parallel_for.ok_or_else(|| Error::not_implemented("parallel_for"))?;
    let shared = Shared { f: &f, panicked: AtomicBool::new(false) };
    // SAFETY: the trampoline matches `F`; `shared` outlives the call, which blocks until done.
    unsafe {
        run(ctx.raw(), count, grain, Some(range_trampoline::<F>), (&raw const shared).cast_mut().cast());
    }
    if shared.panicked.load(Ordering::Relaxed) {
        panic!("a parallel_for chunk panicked (see the log)");
    }
    Ok(())
}

/// Handle of a background job.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct JobHandle(u64);

impl JobHandle {
    /// True if the job ran inline in [`spawn`] (no workers or the queue was full).
    pub fn ran_inline(self) -> bool {
        self.0 == 0
    }

    /// Waits for the job, helping with queued jobs meanwhile. Do not call it inside systems:
    /// it would stall the tick.
    pub fn wait(self) {
        if let Some(wait) = crate::engine::api().and_then(|a| a.job_wait) {
            // SAFETY: plain value arguments.
            unsafe { wait(crate::engine::engine(), self.0) };
        }
    }
}

unsafe extern "C" fn once_trampoline<F: FnOnce() + Send + 'static>(user: *mut c_void) {
    // SAFETY: `user` came from `Box::into_raw` in `spawn` and the engine calls this exactly once.
    let f = unsafe { Box::from_raw(user.cast::<F>()) };
    let _ = catch_unwind(AssertUnwindSafe(f)); // a panic is logged by the hook and stops here
}

/// Runs `f` as a background job. The closure owns what it uses (`'static`); hand results back
/// through owned shared data (for example an `Arc` you keep) and read them after
/// [`JobHandle::wait`]. The engine waits for all jobs before it unloads the game module.
pub fn spawn<F: FnOnce() + Send + 'static>(priority: Priority, f: F) -> Result<JobHandle> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let spawn = api.job_spawn.ok_or_else(|| Error::not_implemented("job_spawn"))?;
    let user = Box::into_raw(Box::new(f)).cast::<c_void>();
    // SAFETY: the trampoline matches `F` and takes ownership of `user`.
    let handle = unsafe { spawn(crate::engine::engine(), priority as u32, Some(once_trampoline::<F>), user) };
    Ok(JobHandle(handle))
}
