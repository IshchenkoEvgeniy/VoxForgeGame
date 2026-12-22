//! Actions and modes (docs/architecture/10-game-modes.md; ADR-058).
//!
//! The game names what the player does; which key it is belongs to the player, and scenarios and AI
//! agents do the same with the command `input.action`.
//!
//! ```ignore
//! app.mode("mygame:play").captures_mouse().define()?;
//! app.mode("mygame:pause").pauses().define()?;
//! app.action("mygame:jump").keys(&["Space"]).modes(&["mygame:play"]).register()?;
//! app.action("mygame:menu").keys(&["Escape"]).modes(&["mygame:play"])
//!     .command("mode.push", r#"{"mode":"mygame:pause"}"#).register()?;
//! // in a system:
//! if ctx.input()?.pressed("mygame:jump") { /* ... */ }
//! ```

use vf_sys as sys;

use crate::game::App;
use crate::system::SysCtx;
use crate::{Error, Result};

/// Declaration of an action, started by [`App::action`].
pub struct ActionBuilder<'a> {
    _app: &'a mut App,
    name: &'a str,
    doc: &'a str,
    kind: u32,
    keys: &'a [&'a str],
    modes: &'a [&'a str],
    command: &'a str,
    args: &'a str,
}

fn strings(list: &[&str]) -> Vec<sys::VfStr> {
    list.iter().map(|s| sys::VfStr::from_str(s)).collect()
}

impl<'a> ActionBuilder<'a> {
    pub fn doc(mut self, doc: &'a str) -> Self {
        self.doc = doc;
        self
    }

    /// Default keys: `"W"`, `"Space"`, `"Shift"`, `"MouseLeft"`, `"WheelUp"`; `"MouseMove"` for motions.
    pub fn keys(mut self, keys: &'a [&'a str]) -> Self {
        self.keys = keys;
        self
    }

    /// Heard only while one of these modes is on top of the stack; without them always.
    pub fn modes(mut self, modes: &'a [&'a str]) -> Self {
        self.modes = modes;
        self
    }

    /// Two axes summed over a tick (the mouse) instead of a button.
    pub fn motion(mut self) -> Self {
        self.kind = sys::VF_ACTION_MOTION;
        self
    }

    /// Runs a command when it is pressed, also while the simulation stands still: menus.
    pub fn command(mut self, name: &'a str, args_json: &'a str) -> Self {
        self.command = name;
        self.args = args_json;
        self
    }

    pub fn register(self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.action_register.ok_or_else(|| Error::not_implemented("action_register"))?;
        let (keys, modes) = (strings(self.keys), strings(self.modes));
        let desc = sys::VfActionDesc {
            struct_size: size_of::<sys::VfActionDesc>() as u32,
            name: sys::VfStr::from_str(self.name),
            kind: self.kind,
            keys: keys.as_ptr(),
            key_count: keys.len() as u32,
            modes: modes.as_ptr(),
            mode_count: modes.len() as u32,
            command: sys::VfStr::from_str(self.command),
            command_args_json: sys::VfStr::from_str(self.args),
            doc: sys::VfStr::from_str(self.doc),
        };
        // SAFETY: desc, its arrays and strings are valid for the call; the engine copies them.
        Error::check(unsafe { register(crate::engine::engine(), &desc) })
    }
}

/// Declaration of a mode, started by [`App::mode`].
pub struct ModeBuilder<'a> {
    _app: &'a mut App,
    name: &'a str,
    doc: &'a str,
    flags: u32,
}

impl<'a> ModeBuilder<'a> {
    pub fn doc(mut self, doc: &'a str) -> Self {
        self.doc = doc;
        self
    }

    /// Hides the cursor and keeps it while the mode is on top.
    pub fn captures_mouse(mut self) -> Self {
        self.flags |= sys::VF_MODE_CAPTURE_MOUSE;
        self
    }

    /// The simulation stands still while the mode is in the stack.
    pub fn pauses(mut self) -> Self {
        self.flags |= sys::VF_MODE_PAUSE;
        self
    }

    pub fn define(self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let define = api.mode_define.ok_or_else(|| Error::not_implemented("mode_define"))?;
        let desc = sys::VfModeDesc {
            struct_size: size_of::<sys::VfModeDesc>() as u32,
            name: sys::VfStr::from_str(self.name),
            flags: self.flags,
            doc: sys::VfStr::from_str(self.doc),
        };
        // SAFETY: desc and its strings are valid for the call; the engine copies them.
        Error::check(unsafe { define(crate::engine::engine(), &desc) })
    }
}

impl App {
    /// Something the player does. `name` must look like `"namespace:snake_name"`. Modes come first.
    pub fn action<'a>(&'a mut self, name: &'a str) -> ActionBuilder<'a> {
        ActionBuilder {
            _app: self,
            name,
            doc: "",
            kind: sys::VF_ACTION_BUTTON,
            keys: &[],
            modes: &[],
            command: "",
            args: "",
        }
    }

    /// A mode of the game: playing, an open inventory, a pause. Commands `mode.push`, `mode.pop` and
    /// `mode.switch` move between them.
    pub fn mode<'a>(&'a mut self, name: &'a str) -> ModeBuilder<'a> {
        ModeBuilder { _app: self, name, doc: "", flags: 0 }
    }
}

/// The actions of this tick, from [`SysCtx::input`]. An unknown name reads as not pressed.
#[derive(Clone, Copy)]
pub struct Input<'a> {
    states: &'a [sys::VfActionState],
}

impl Input<'_> {
    fn state(&self, action: &str) -> Option<&sys::VfActionState> {
        // SAFETY: the names belong to the engine and live as long as the states do.
        self.states.iter().find(|s| unsafe { s.name.as_str() } == action)
    }

    fn has(&self, action: &str, flag: u32) -> bool {
        self.state(action).is_some_and(|s| s.flags & flag != 0)
    }

    /// Held now (a tap shorter than a tick lasts one tick).
    pub fn down(&self, action: &str) -> bool {
        self.has(action, sys::VF_ACTION_DOWN)
    }

    /// Went down since the last tick.
    pub fn pressed(&self, action: &str) -> bool {
        self.has(action, sys::VF_ACTION_PRESSED)
    }

    pub fn released(&self, action: &str) -> bool {
        self.has(action, sys::VF_ACTION_RELEASED)
    }

    /// Motion since the last tick: pixels to the right and down.
    pub fn motion(&self, action: &str) -> (f32, f32) {
        self.state(action).map_or((0.0, 0.0), |s| (s.x, s.y))
    }

    /// `plus` held gives 1, `minus` -1, both 0.
    pub fn axis(&self, plus: &str, minus: &str) -> f32 {
        f32::from(self.down(plus)) - f32::from(self.down(minus))
    }
}

impl SysCtx<'_> {
    /// All actions as they are in this tick (one boundary call).
    pub fn input(&self) -> Result<Input<'_>> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let read = api.input_read.ok_or_else(|| Error::not_implemented("input_read"))?;
        let mut ptr = core::ptr::null();
        let mut n = 0u32;
        // SAFETY: `raw` is the live context; valid out-pointers.
        Error::check(unsafe { read(self.raw(), &mut ptr, &mut n) })?;
        if n == 0 || ptr.is_null() {
            return Ok(Input { states: &[] });
        }
        // SAFETY: the engine keeps the array unchanged during the invocation, which `&self` cannot
        // outlive.
        Ok(Input { states: unsafe { core::slice::from_raw_parts(ptr, n as usize) } })
    }
}
