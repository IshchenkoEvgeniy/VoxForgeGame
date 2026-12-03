//! Logging through the engine's structured logger (`logs/latest.jsonl`).
//! Cold path only: never log from per-entity loops (docs/rules/performance.md).

use vf_sys as sys;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
#[repr(u32)]
pub enum Level {
    Trace = sys::VF_LOG_TRACE,
    Debug = sys::VF_LOG_DEBUG,
    Info = sys::VF_LOG_INFO,
    Warn = sys::VF_LOG_WARN,
    Error = sys::VF_LOG_ERROR,
}

#[doc(hidden)]
pub fn write(level: Level, module: &str, file: &str, line: u32, msg: &str) {
    match crate::engine::api().and_then(|api| api.log) {
        // SAFETY: all strings are borrowed for the duration of the call only (docs/rules/ffi.md).
        Some(log) => unsafe {
            log(
                crate::engine::engine(),
                level as u32,
                sys::VfStr::from_str(module),
                sys::VfStr::from_str(file),
                line,
                sys::VfStr::from_str(msg),
            )
        },
        None => eprintln!("[{level:?}] {module}: {msg}"),
    }
}

#[macro_export]
macro_rules! log {
    ($level:expr, $($arg:tt)*) => {
        $crate::log::write($level, module_path!(), file!(), line!(), &::std::format!($($arg)*))
    };
}
#[macro_export]
macro_rules! debug { ($($arg:tt)*) => { $crate::log!($crate::log::Level::Debug, $($arg)*) }; }
#[macro_export]
macro_rules! info { ($($arg:tt)*) => { $crate::log!($crate::log::Level::Info, $($arg)*) }; }
#[macro_export]
macro_rules! warn { ($($arg:tt)*) => { $crate::log!($crate::log::Level::Warn, $($arg)*) }; }
#[macro_export]
macro_rules! error { ($($arg:tt)*) => { $crate::log!($crate::log::Level::Error, $($arg)*) }; }
