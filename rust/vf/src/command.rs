//! Commands and queries: the single entry point for changing or inspecting the world from outside
//! (console, RPC, MCP tools, scenarios) — docs/architecture/09-ai-integration.md.
//!
//! ```ignore
//! /// Makes the colony say something.
//! #[derive(Clone, Copy, vf::Schema)]
//! #[repr(C)]
//! pub struct Say {
//!     /// Text to log.
//!     pub text: vf::StringId,
//!     #[vf(default = 1)]
//!     pub times: u32,
//! }
//!
//! impl vf::Command for Say {
//!     const NAME: &'static str = "colony.say";
//!     fn apply(&self, ctx: &mut vf::CmdCtx, out: &mut vf::JsonOut) -> vf::Result<()> {
//!         out.begin_object().field_u64("said", self.times as u64).end_object();
//!         Ok(())
//!     }
//! }
//! ```

use core::ffi::c_void;
use vf_sys as sys;

use crate::schema::Schema;
use crate::system::{Resource, SimTime, SysCtx};
use crate::{Error, Result};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CommandKind {
    /// Changes the world. Applied between ticks, recorded in `commands.jsonl` (replays).
    Command,
    /// Read-only. Never journaled.
    Query,
}

/// A command or query declared by the game. The struct's fields are the arguments; its doc
/// comment is the description shown to people and AI agents.
pub trait Command: Schema {
    /// `"namespace.verb_object"`, e.g. `"colony.designate_mine"`.
    const NAME: &'static str;
    const KIND: CommandKind = CommandKind::Command;
    /// `VF_CMD_FLAG_*`. Default: exposed as an MCP tool.
    const FLAGS: u32 = sys::VF_CMD_FLAG_AI_EXPOSED;
    /// Example arguments as JSON, shown by `cmd.describe`.
    const EXAMPLE: &'static str = "";

    /// Checks the arguments against the world before anything changes. Return
    /// [`Error::validation`] with a message that tells the caller how to fix the call.
    fn validate(&self, _ctx: &mut CmdCtx) -> Result<()> {
        Ok(())
    }

    /// Applies the command and writes its JSON result (`null` if nothing is written).
    fn apply(&self, ctx: &mut CmdCtx, out: &mut JsonOut) -> Result<()>;
}

/// Context of a command invocation. Valid only during the call.
pub struct CmdCtx {
    raw: *mut sys::VfCmdCtx,
}

impl CmdCtx {
    /// The system-context view (resources, RNG). Commands run between ticks: `tick()` is the last
    /// completed tick.
    pub fn sys(&mut self) -> SysCtx<'_> {
        let raw = crate::engine::api()
            .and_then(|api| api.cmd_ctx_as_system)
            // SAFETY: `raw` is the live command context of this call.
            .map(|f| unsafe { f(self.raw) })
            .unwrap_or(core::ptr::null_mut());
        let mut ctx = SysCtx::new(raw, 0, 0.0);
        let (tick, dt) = ctx.resource::<SimTime>().map(|t| (t.tick, t.dt)).unwrap_or((0, 0.0));
        ctx = SysCtx::new(raw, tick, dt);
        ctx
    }

    /// Last completed simulation tick.
    pub fn tick(&mut self) -> u64 {
        self.sys().tick()
    }

    /// Runs `f` with mutable access to a resource.
    pub fn with_resource_mut<R: Resource, T>(&mut self, f: impl FnOnce(&mut R) -> T) -> Result<T> {
        let mut sys = self.sys();
        let r = sys.resource_mut::<R>()?;
        Ok(f(r))
    }

    /// Reads a resource (copied out: resources are plain `Copy` data).
    pub fn resource<R: Resource>(&mut self) -> Result<R> {
        let sys = self.sys();
        sys.resource::<R>().copied()
    }
}

/// JSON result writer of a command. Calls can be chained:
/// `out.begin_object().field_str("name", "x").field_u64("n", 3).end_object();`
pub struct JsonOut {
    raw: *mut sys::VfJsonWriter,
}

macro_rules! json_call {
    ($self:ident, $f:ident $(, $arg:expr)*) => {{
        if let Some(f) = crate::engine::api().and_then(|api| api.$f) {
            // SAFETY: `raw` is the live writer of the current command call.
            unsafe { f($self.raw $(, $arg)*) }
        }
        $self
    }};
}

impl JsonOut {
    pub fn begin_object(&mut self) -> &mut Self {
        json_call!(self, json_begin_object)
    }
    pub fn end_object(&mut self) -> &mut Self {
        json_call!(self, json_end_object)
    }
    pub fn begin_array(&mut self) -> &mut Self {
        json_call!(self, json_begin_array)
    }
    pub fn end_array(&mut self) -> &mut Self {
        json_call!(self, json_end_array)
    }
    pub fn key(&mut self, key: &str) -> &mut Self {
        json_call!(self, json_key, sys::VfStr::from_str(key))
    }
    pub fn str(&mut self, v: &str) -> &mut Self {
        json_call!(self, json_string, sys::VfStr::from_str(v))
    }
    pub fn i64(&mut self, v: i64) -> &mut Self {
        json_call!(self, json_i64, v)
    }
    /// Values above `i64::MAX` are written as floating point.
    pub fn u64(&mut self, v: u64) -> &mut Self {
        match i64::try_from(v) {
            Ok(i) => self.i64(i),
            Err(_) => self.f64(v as f64),
        }
    }
    pub fn f64(&mut self, v: f64) -> &mut Self {
        json_call!(self, json_f64, v)
    }
    pub fn bool(&mut self, v: bool) -> &mut Self {
        json_call!(self, json_bool, v)
    }
    pub fn null(&mut self) -> &mut Self {
        json_call!(self, json_null)
    }

    pub fn field_str(&mut self, key: &str, v: &str) -> &mut Self {
        self.key(key).str(v)
    }
    pub fn field_i64(&mut self, key: &str, v: i64) -> &mut Self {
        self.key(key).i64(v)
    }
    pub fn field_u64(&mut self, key: &str, v: u64) -> &mut Self {
        self.key(key).u64(v)
    }
    pub fn field_f64(&mut self, key: &str, v: f64) -> &mut Self {
        self.key(key).f64(v)
    }
    pub fn field_bool(&mut self, key: &str, v: bool) -> &mut Self {
        self.key(key).bool(v)
    }
}

fn set_error(e: &Error) {
    if let Some(f) = crate::engine::api().and_then(|api| api.error_set) {
        // SAFETY: the engine copies the message.
        unsafe { f(crate::engine::engine(), sys::VfStr::from_str(&e.message)) }
    }
}

/// Like `game::guard`, but errors are the caller's business (validation failures are normal):
/// the message goes to `last_error` for the RPC response instead of the error log.
fn guard_cmd(f: impl FnOnce() -> Result<()>) -> sys::VfResult {
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)) {
        Ok(Ok(())) => sys::VF_OK,
        Ok(Err(e)) => {
            set_error(&e);
            e.code
        }
        Err(_) => {
            set_error(&Error::new(sys::VF_ERR_GAME_PANIC, "the command panicked (see the log for details)"));
            sys::VF_ERR_GAME_PANIC
        }
    }
}

pub(crate) unsafe extern "C" fn validate_trampoline<C: Command>(
    ctx: *mut sys::VfCmdCtx,
    args: *const c_void,
    _user: *mut c_void,
) -> sys::VfResult {
    // SAFETY: the engine decoded `args` with C's schema into a buffer of C's size and alignment.
    let args = unsafe { &*args.cast::<C>() };
    guard_cmd(|| args.validate(&mut CmdCtx { raw: ctx }))
}

pub(crate) unsafe extern "C" fn apply_trampoline<C: Command>(
    ctx: *mut sys::VfCmdCtx,
    args: *const c_void,
    out: *mut sys::VfJsonWriter,
    _user: *mut c_void,
) -> sys::VfResult {
    // SAFETY: as in validate_trampoline.
    let args = unsafe { &*args.cast::<C>() };
    guard_cmd(|| args.apply(&mut CmdCtx { raw: ctx }, &mut JsonOut { raw: out }))
}
