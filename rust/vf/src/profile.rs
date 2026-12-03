//! Profiling through the engine's Tracy instance. Do not use the `tracy-client` crate in games:
//! a second Tracy instance inside the dll breaks traces (docs/architecture/02-cpp-rust-boundary.md).

use vf_sys as sys;

/// Ends the zone when dropped. Create with [`profile_scope!`](crate::profile_scope).
pub struct ProfileScope {
    zone: u64,
}

impl ProfileScope {
    #[doc(hidden)]
    pub fn new(name: &str, file: &str, line: u32) -> Self {
        let zone = match crate::engine::api().and_then(|api| api.profile_begin) {
            // SAFETY: strings are borrowed for the call; the engine copies them.
            Some(begin) => unsafe {
                begin(crate::engine::engine(), sys::VfStr::from_str(name), sys::VfStr::from_str(file), line)
            },
            None => 0,
        };
        Self { zone }
    }
}

impl Drop for ProfileScope {
    fn drop(&mut self) {
        if let Some(end) = crate::engine::api().and_then(|api| api.profile_end) {
            // SAFETY: `zone` came from profile_begin of the same engine.
            unsafe { end(crate::engine::engine(), self.zone) }
        }
    }
}

/// Records a value on a Tracy plot.
pub fn plot(name: &str, value: f64) {
    if let Some(plot) = crate::engine::api().and_then(|api| api.profile_plot) {
        // SAFETY: the engine interns the name; borrowed for the call only.
        unsafe { plot(crate::engine::engine(), sys::VfStr::from_str(name), value) }
    }
}

/// Profiles the rest of the enclosing scope: `vf::profile_scope!("mygame:pathfinding");`
#[macro_export]
macro_rules! profile_scope {
    ($name:expr) => {
        let _vf_profile_scope = $crate::profile::ProfileScope::new($name, file!(), line!());
    };
}
