//! The game module entry point: [`Game`], [`App`] and [`export_game!`](crate::export_game).

use core::ffi::c_void;
use std::panic::{AssertUnwindSafe, catch_unwind};
use vf_sys as sys;

use crate::command::{Command, CommandKind, apply_trampoline, validate_trampoline};
use crate::schema::Schema;
use crate::system::{Phase, Resource, SystemFn, system_trampoline};
use crate::{Error, Result};

/// Implemented by every game crate. The implementing type carries no state (principle P2):
/// persistent data lives in engine-owned components and resources.
pub trait Game: 'static {
    /// Short identifier, e.g. `"mygame"`.
    const NAME: &'static str;
    const VERSION: &'static str;

    /// Register systems, components, commands, channels and modes. Called at startup and again
    /// after every hot reload (`reload == true`).
    fn init(app: &mut App, reload: bool) -> Result<()>;

    /// Called at a tick boundary right before the module is unloaded for hot reload.
    fn before_reload() {}

    fn shutdown() {}
}

/// Registration interface handed to [`Game::init`].
pub struct App {
    _private: (),
}

impl App {
    /// Registers a system without component terms, run once every `every_n_ticks` ticks
    /// (0 or 1 = every tick). `name` must look like `"namespace:snake_name"`.
    pub fn system(&mut self, name: &str, phase: Phase, every_n_ticks: u32, f: SystemFn) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.system_register.ok_or_else(|| Error::not_implemented("system_register"))?;
        let desc = sys::VfSystemDesc {
            struct_size: size_of::<sys::VfSystemDesc>() as u32,
            name: sys::VfStr::from_str(name),
            phase: phase as u32,
            terms: core::ptr::null(),
            term_count: 0,
            resources: core::ptr::null(),
            resource_count: 0,
            every_n_ticks,
            flags: 0,
            run_after: core::ptr::null(),
            run_after_count: 0,
            run_before: core::ptr::null(),
            run_before_count: 0,
            mode: sys::VfStr::EMPTY,
            grain: 0,
            r#fn: Some(system_trampoline),
            user: f as *mut c_void,
        };
        let mut id = 0;
        // SAFETY: desc and its strings are valid for the call; the engine copies what it keeps.
        Error::check(unsafe { register(crate::engine::engine(), &desc, &mut id) })
    }

    /// Registers a world resource with its default value. On hot reload the engine keeps the
    /// current value (and migrates it field by field if the struct changed).
    pub fn resource<R: Resource + Schema + Default>(&mut self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.resource_register.ok_or_else(|| Error::not_implemented("resource_register"))?;
        let desc = R::type_desc();
        // SAFETY: the derive macro builds `desc.name` from a string literal ('static UTF-8).
        let name = unsafe { desc.name.as_str() };
        if name != R::NAME {
            return Err(Error::new(
                sys::VF_ERR_INVALID_ARG,
                format!(
                    "resource schema is named '{name}' but Resource::NAME is '{}': add #[vf(name = \"{}\")]",
                    R::NAME,
                    R::NAME
                ),
            ));
        }
        let initial = R::default();
        let mut id = 0;
        // SAFETY: `desc` is 'static; `initial` is valid for the call and copied by the engine.
        Error::check(unsafe {
            register(crate::engine::engine(), desc, (&initial as *const R).cast(), &mut id)
        })
    }

    /// Registers a command or query (see [`Command`]).
    pub fn command<C: Command>(&mut self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.command_register.ok_or_else(|| Error::not_implemented("command_register"))?;
        let desc = sys::VfCommandDesc {
            struct_size: size_of::<sys::VfCommandDesc>() as u32,
            name: sys::VfStr::from_str(C::NAME),
            kind: match C::KIND {
                CommandKind::Command => sys::VF_CMD_KIND_COMMAND,
                CommandKind::Query => sys::VF_CMD_KIND_QUERY,
            },
            flags: C::FLAGS,
            cost_hint: sys::VF_COST_CHEAP,
            doc: sys::VfStr::EMPTY, // the engine takes the schema's doc comment
            example_json: sys::VfStr::from_str(C::EXAMPLE),
            args_type: C::type_desc(),
            result_schema_json: sys::VfStr::EMPTY,
            validate: Some(validate_trampoline::<C>),
            apply: Some(apply_trampoline::<C>),
            user: core::ptr::null_mut(),
        };
        // SAFETY: desc and its strings are valid for the call; the engine copies what it keeps.
        Error::check(unsafe { register(crate::engine::engine(), &desc) })
    }
}

/// Runs game code with panic protection: a panic must never unwind into the engine (UB).
pub(crate) fn guard(f: impl FnOnce() -> Result<()>) -> sys::VfResult {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(())) => sys::VF_OK,
        Ok(Err(e)) => {
            crate::error!("{e}");
            e.code
        }
        Err(_) => sys::VF_ERR_GAME_PANIC, // already logged by the panic hook
    }
}

fn install_panic_hook() {
    std::panic::set_hook(Box::new(|info| {
        let msg = if let Some(s) = info.payload().downcast_ref::<&str>() {
            (*s).to_owned()
        } else if let Some(s) = info.payload().downcast_ref::<String>() {
            s.clone()
        } else {
            "non-string panic payload".to_owned()
        };
        let (file, line) = info.location().map(|l| (l.file(), l.line())).unwrap_or(("?", 0));
        crate::log::write(crate::log::Level::Error, "panic", file, line, &format!("game panicked: {msg}"));
    }));
}

#[doc(hidden)]
pub struct GameApiStatic(pub sys::VfGameApi);
// SAFETY: the table is immutable and only holds pointers to 'static strings and functions.
unsafe impl Sync for GameApiStatic {}

#[doc(hidden)]
pub const fn game_api<G: Game>() -> GameApiStatic {
    GameApiStatic(sys::VfGameApi {
        struct_size: size_of::<sys::VfGameApi>() as u32,
        abi_major: sys::VF_ABI_MAJOR,
        abi_minor: sys::VF_ABI_MINOR,
        name: sys::VfStr::from_str(G::NAME),
        version: sys::VfStr::from_str(G::VERSION),
        init: Some(init_trampoline::<G>),
        before_reload: Some(before_reload_trampoline::<G>),
        shutdown: Some(shutdown_trampoline::<G>),
    })
}

#[doc(hidden)]
pub fn entry(api: &'static GameApiStatic, abi_major: u32, _abi_minor: u32) -> *const sys::VfGameApi {
    if abi_major != sys::VF_ABI_MAJOR { core::ptr::null() } else { &api.0 }
}

unsafe extern "C" fn init_trampoline<G: Game>(
    engine: *mut sys::VfEngine,
    api: *const sys::VfEngineApi,
    is_reload: bool,
) -> sys::VfResult {
    crate::engine::connect(engine, api);
    install_panic_hook();
    guard(|| G::init(&mut App { _private: () }, is_reload))
}

unsafe extern "C" fn before_reload_trampoline<G: Game>(_engine: *mut sys::VfEngine) -> sys::VfResult {
    let r = guard(|| {
        G::before_reload();
        Ok(())
    });
    let _ = std::panic::take_hook(); // the hook's code is about to be unloaded
    crate::engine::disconnect();
    r
}

unsafe extern "C" fn shutdown_trampoline<G: Game>(_engine: *mut sys::VfEngine) {
    let _ = guard(|| {
        G::shutdown();
        Ok(())
    });
    let _ = std::panic::take_hook();
    crate::engine::disconnect();
}

/// Exports a [`Game`] implementation as the module entry point `vf_game_entry`.
#[macro_export]
macro_rules! export_game {
    ($game:ty) => {
        #[allow(unsafe_code)]
        #[unsafe(no_mangle)]
        pub extern "C" fn vf_game_entry(abi_major: u32, abi_minor: u32) -> *const $crate::sys::VfGameApi {
            static API: $crate::game::GameApiStatic = $crate::game::game_api::<$game>();
            $crate::game::entry(&API, abi_major, abi_minor)
        }
    };
}
