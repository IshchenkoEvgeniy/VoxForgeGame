//! Connection to the engine instance that loaded this module.
//!
//! These two pointers are the only process-global state allowed in a game module: they describe the
//! connection, not game state, and are re-set by every `init` (including after hot reload).

use core::sync::atomic::{AtomicPtr, Ordering};
use vf_sys as sys;

static ENGINE: AtomicPtr<sys::VfEngine> = AtomicPtr::new(core::ptr::null_mut());
static API: AtomicPtr<sys::VfEngineApi> = AtomicPtr::new(core::ptr::null_mut());

pub(crate) fn connect(engine: *mut sys::VfEngine, api: *const sys::VfEngineApi) {
    ENGINE.store(engine, Ordering::Release);
    API.store(api as *mut _, Ordering::Release);
}

pub(crate) fn disconnect() {
    API.store(core::ptr::null_mut(), Ordering::Release);
    ENGINE.store(core::ptr::null_mut(), Ordering::Release);
}

pub(crate) fn engine() -> *mut sys::VfEngine {
    ENGINE.load(Ordering::Acquire)
}

/// The engine API table, if the module is connected.
pub(crate) fn api() -> Option<&'static sys::VfEngineApi> {
    let p = API.load(Ordering::Acquire);
    // SAFETY: the engine keeps its API table alive for the whole process lifetime; the pointer is
    // either null or was handed to us by the engine in `init`.
    unsafe { p.as_ref() }
}
