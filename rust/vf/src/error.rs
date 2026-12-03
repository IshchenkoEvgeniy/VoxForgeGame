use core::fmt;
use vf_sys as sys;

/// An engine error: a `VF_ERR_*` code plus the engine's explanation (`last_error`).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error {
    pub code: u32,
    pub message: String,
}

pub type Result<T> = core::result::Result<T, Error>;

impl Error {
    pub fn new(code: u32, message: impl Into<String>) -> Self {
        Self { code, message: message.into() }
    }

    pub fn not_implemented(what: &str) -> Self {
        Self::new(sys::VF_ERR_NOT_IMPLEMENTED, format!("{what} is not implemented in this engine build"))
    }

    /// Invalid command arguments. The message should tell the caller how to fix the call.
    pub fn validation(message: impl Into<String>) -> Self {
        Self::new(sys::VF_ERR_VALIDATION, message)
    }

    /// Converts a `VfResult` into `Result`, fetching the engine's message on failure.
    pub(crate) fn check(code: sys::VfResult) -> Result<()> {
        if code == sys::VF_OK {
            return Ok(());
        }
        let message = crate::engine::api()
            .and_then(|api| api.last_error)
            // SAFETY: last_error returns a string owned by the engine, valid until the next failing
            // call on this thread; we copy it immediately.
            .map(|f| unsafe { f(crate::engine::engine()).as_str() }.to_owned())
            .unwrap_or_default();
        Err(Self { code, message })
    }

    pub fn code_name(&self) -> &'static str {
        match self.code {
            sys::VF_ERR_INVALID_ARG => "INVALID_ARG",
            sys::VF_ERR_INVALID_HANDLE => "INVALID_HANDLE",
            sys::VF_ERR_WRONG_PHASE => "WRONG_PHASE",
            sys::VF_ERR_NOT_FOUND => "NOT_FOUND",
            sys::VF_ERR_ALREADY_EXISTS => "ALREADY_EXISTS",
            sys::VF_ERR_OUT_OF_MEMORY => "OUT_OF_MEMORY",
            sys::VF_ERR_BUFFER_TOO_SMALL => "BUFFER_TOO_SMALL",
            sys::VF_ERR_SCHEMA_MISMATCH => "SCHEMA_MISMATCH",
            sys::VF_ERR_ABI_MISMATCH => "ABI_MISMATCH",
            sys::VF_ERR_NOT_LOADED => "NOT_LOADED",
            sys::VF_ERR_CANCELLED => "CANCELLED",
            sys::VF_ERR_GAME_PANIC => "GAME_PANIC",
            sys::VF_ERR_VALIDATION => "VALIDATION",
            sys::VF_ERR_NOT_IMPLEMENTED => "NOT_IMPLEMENTED",
            _ => "UNKNOWN",
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "VF_ERR_{} ({}): {}", self.code_name(), self.code, self.message)
    }
}

impl std::error::Error for Error {}
