//! The game module entry point: [`Game`], [`App`] and [`export_game!`](crate::export_game).

use core::ffi::c_void;
use std::panic::{AssertUnwindSafe, catch_unwind};
use vf_sys as sys;

use crate::command::{Command, CommandKind, apply_trampoline, validate_trampoline};
use crate::ecs::Component;
use crate::query::Query;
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
    /// Starts declaring a system over query `Q` (columns with read/write access; `()` for none).
    /// Finish with [`SystemBuilder::run`]. `name` must look like `"namespace:snake_name"`.
    ///
    /// ```ignore
    /// app.system::<(vf::Write<Needs>, vf::Read<Position>)>("mygame:hunger", vf::Phase::Tick)
    ///     .every(10)
    ///     .with::<Colonist>()
    ///     .res_mut::<Stats>()
    ///     .after("mygame:eat")
    ///     .run(hunger)?;
    /// ```
    pub fn system<Q: Query>(&mut self, name: &str, phase: Phase) -> SystemBuilder<'_, Q> {
        SystemBuilder {
            _app: self,
            name: name.to_owned(),
            phase,
            every: 1,
            flags: 0,
            grain: 0,
            filters: Vec::new(),
            resources: Vec::new(),
            after: Vec::new(),
            before: Vec::new(),
            mode: String::new(),
            _query: core::marker::PhantomData,
        }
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

    /// Registers an event type. `capacity` bounds events per tick (0 = 1024); extra events are
    /// dropped with a warning. Events are transient: after a hot reload with a changed layout
    /// the retained ones are dropped, never migrated.
    pub fn event<E: crate::Event>(&mut self, capacity: u32) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.event_register.ok_or_else(|| Error::not_implemented("event_register"))?;
        let desc = E::type_desc();
        // SAFETY: the derive macro builds `desc.name` from a string literal ('static UTF-8).
        let name = unsafe { desc.name.as_str() };
        if name != E::NAME {
            return Err(Error::new(
                sys::VF_ERR_INVALID_ARG,
                format!(
                    "event schema is named '{name}' but Event::NAME is '{}': add #[vf(name = \"{}\")]",
                    E::NAME,
                    E::NAME
                ),
            ));
        }
        let mut id = 0;
        // SAFETY: `desc` is 'static; the engine deep-copies it.
        Error::check(unsafe { register(crate::engine::engine(), desc, capacity, &mut id) })
    }

    /// Registers a component type. On hot reload existing values stay in the engine; if the struct
    /// changed, every value is migrated field by field (matched by name, see `renamed_from`).
    pub fn component<C: Component>(&mut self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.component_register.ok_or_else(|| Error::not_implemented("component_register"))?;
        let desc = C::type_desc();
        // SAFETY: the derive macro builds `desc.name` from a string literal ('static UTF-8).
        let name = unsafe { desc.name.as_str() };
        if name != C::NAME {
            return Err(Error::new(
                sys::VF_ERR_INVALID_ARG,
                format!(
                    "component schema is named '{name}' but Component::NAME is '{}': add #[vf(name = \"{}\")]",
                    C::NAME,
                    C::NAME
                ),
            ));
        }
        let mut id = 0;
        // SAFETY: `desc` is 'static; the engine deep-copies it.
        Error::check(unsafe { register(crate::engine::engine(), desc, &mut id) })
    }

    /// Registers a voxel channel. On hot reload the engine keeps its values; changing the bits or
    /// the storage of a channel needs a restart.
    pub fn channel<C: crate::VoxelChannel>(&mut self) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.channel_register.ok_or_else(|| Error::not_implemented("channel_register"))?;
        let desc = sys::VfChannelDesc {
            struct_size: size_of::<sys::VfChannelDesc>() as u32,
            name: sys::VfStr::from_str(C::NAME),
            element_bits: C::BITS,
            storage: C::STORAGE as u32,
            persistence: if C::DERIVED { sys::VF_CHANNEL_DERIVED } else { sys::VF_CHANNEL_AUTHORITATIVE },
            default_value: C::DEFAULT,
            flags: 0,
            doc: sys::VfStr::from_str(C::DOC),
        };
        let mut id = 0;
        // SAFETY: desc and its strings are valid for the call; the engine copies them.
        Error::check(unsafe { register(crate::engine::engine(), &desc, &mut id) })
    }

    /// Calls `f` in `phase` whenever voxels of `channels` changed (an empty list: any channel). The
    /// function runs alone, like an exclusive system, and may edit voxels; those edits reach the
    /// subscribers of this phase in the next tick. `name` must look like `"namespace:snake_name"`.
    pub fn on_voxel_change(
        &mut self,
        name: &str,
        phase: Phase,
        channels: &[crate::voxel::ChannelId],
        f: crate::voxel::VoxelChangeFn,
    ) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let subscribe = api.voxel_subscribe.ok_or_else(|| Error::not_implemented("voxel_subscribe"))?;
        let desc = sys::VfVoxelSubscriptionDesc {
            struct_size: size_of::<sys::VfVoxelSubscriptionDesc>() as u32,
            name: sys::VfStr::from_str(name),
            channels: channels.as_ptr(),
            channel_count: channels.len() as u32,
            phase: phase as u32,
            r#fn: Some(crate::voxel::change_trampoline),
            user: f as *mut c_void,
        };
        // SAFETY: desc, its array and strings are valid for the call; the engine copies them.
        Error::check(unsafe { subscribe(crate::engine::engine(), &desc) })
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

type IdFn = fn() -> Result<u32>;

/// Declaration of one system, started by [`App::system`]. Nothing is registered until
/// [`run`](Self::run).
pub struct SystemBuilder<'a, Q: Query> {
    _app: &'a mut App,
    name: String,
    phase: Phase,
    every: u32,
    flags: u32,
    grain: u32,
    filters: Vec<(IdFn, u32)>,
    resources: Vec<(IdFn, u32)>,
    after: Vec<String>,
    before: Vec<String>,
    mode: String,
    _query: core::marker::PhantomData<Q>,
}

fn resource_id<R: Resource>() -> Result<u32> {
    let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
    let find = api.resource_find.ok_or_else(|| Error::not_implemented("resource_find"))?;
    let mut id = 0;
    // SAFETY: valid string and out-pointer for the call.
    Error::check(unsafe {
        find(crate::engine::engine(), sys::VfStr::from_str(R::NAME), size_of::<R>() as u32, &mut id)
    })?;
    Ok(id)
}

impl<Q: Query> SystemBuilder<'_, Q> {
    /// Runs the system with period `n`. With a query, every tick handles 1/n of each table's
    /// rows (each entity once per n ticks, flat load); without one, the system runs every n-th tick.
    pub fn every(mut self, n: u32) -> Self {
        self.every = n.max(1);
        self
    }

    /// Only entities that have component `C` (no data access; works for tags).
    pub fn with<C: Component>(mut self) -> Self {
        self.filters.push((crate::ecs::component_id::<C>, sys::VF_ACCESS_WITH));
        self
    }

    /// Only entities that do not have component `C`.
    pub fn without<C: Component>(mut self) -> Self {
        self.filters.push((crate::ecs::component_id::<C>, sys::VF_ACCESS_WITHOUT));
        self
    }

    /// Declares reading component `C` of any entity with `ctx.get` / `ctx.get_into` (no column,
    /// no filter). Columns of the query are readable without it. Undeclared reads fail: they
    /// would race with systems that write `C` in parallel.
    pub fn lookup<C: Component>(mut self) -> Self {
        self.filters.push((crate::ecs::component_id::<C>, sys::VF_ACCESS_LOOKUP));
        self
    }

    /// Declares read access to resource `R` (required for `ctx.resource::<R>()`; `core:*` excepted).
    pub fn res<R: Resource>(mut self) -> Self {
        self.resources.push((resource_id::<R>, sys::VF_ACCESS_READ));
        self
    }

    /// Declares write access to resource `R` (required for `ctx.resource_mut::<R>()`).
    pub fn res_mut<R: Resource>(mut self) -> Self {
        self.resources.push((resource_id::<R>, sys::VF_ACCESS_WRITE));
        self
    }

    /// Runs after system `name` of the same phase.
    pub fn after(mut self, name: &str) -> Self {
        self.after.push(name.to_owned());
        self
    }

    /// Runs before system `name` of the same phase.
    pub fn before(mut self, name: &str) -> Self {
        self.before.push(name.to_owned());
        self
    }

    /// Runs only while this mode is somewhere in the stack ([`App::mode`]).
    pub fn mode(mut self, name: &str) -> Self {
        self.mode = name.to_owned();
        self
    }

    /// Runs alone, with access to every resource (rare: world-wide or structural work).
    pub fn exclusive(mut self) -> Self {
        self.flags |= sys::VF_SYSTEM_FLAG_EXCLUSIVE;
        self
    }

    /// Declares reading voxels with `ctx.voxels()`.
    pub fn voxels(mut self) -> Self {
        self.flags |= sys::VF_SYSTEM_FLAG_VOXEL_READ;
        self
    }

    /// Declares reading and editing voxels (`ctx.voxels()`, `ctx.voxels_mut()`). Edits are buffered
    /// per task, so systems that edit voxels still run in parallel.
    pub fn voxels_mut(mut self) -> Self {
        self.flags |= sys::VF_SYSTEM_FLAG_VOXEL_READ | sys::VF_SYSTEM_FLAG_VOXEL_EDIT;
        self
    }

    /// Rows per parallel task (0 = the engine decides).
    pub fn grain(mut self, rows: u32) -> Self {
        self.grain = rows;
        self
    }

    /// Registers the system with function `f`. Components and resources it names must already be
    /// registered.
    pub fn run(self, f: SystemFn<Q>) -> Result<()> {
        let api = crate::engine::api().ok_or_else(|| Error::not_implemented("engine connection"))?;
        let register = api.system_register.ok_or_else(|| Error::not_implemented("system_register"))?;
        let mut terms = Vec::with_capacity(Q::LEN + self.filters.len());
        Q::terms(&mut terms)?;
        for (id, access) in &self.filters {
            terms.push(sys::VfTermDesc { component: id()?, access: *access });
        }
        let mut resources = Vec::with_capacity(self.resources.len());
        for (id, access) in &self.resources {
            resources.push(sys::VfResourceAccess { resource: id()?, access: *access });
        }
        let after: Vec<sys::VfStr> = self.after.iter().map(|s| sys::VfStr::from_str(s)).collect();
        let before: Vec<sys::VfStr> = self.before.iter().map(|s| sys::VfStr::from_str(s)).collect();
        let desc = sys::VfSystemDesc {
            struct_size: size_of::<sys::VfSystemDesc>() as u32,
            name: sys::VfStr::from_str(&self.name),
            phase: self.phase as u32,
            terms: terms.as_ptr(),
            term_count: terms.len() as u32,
            resources: resources.as_ptr(),
            resource_count: resources.len() as u32,
            every_n_ticks: self.every,
            flags: self.flags,
            run_after: after.as_ptr(),
            run_after_count: after.len() as u32,
            run_before: before.as_ptr(),
            run_before_count: before.len() as u32,
            mode: sys::VfStr::from_str(&self.mode),
            grain: self.grain,
            r#fn: Some(system_trampoline::<Q>),
            user: f as *mut c_void,
        };
        let mut id = 0;
        // SAFETY: desc, its arrays and strings are valid for the call; the engine copies them.
        Error::check(unsafe { register(crate::engine::engine(), &desc, &mut id) })
    }
}
