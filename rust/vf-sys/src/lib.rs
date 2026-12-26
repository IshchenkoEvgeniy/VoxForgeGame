//! Raw bindings to `engine/include/vf/vf_api.h` (ABI v0.2).
//!
//! Hand-written mirror of the C header until `cargo xtask gen-bindings` (bindgen, needs libclang)
//! is set up. `cargo xtask check-api` compares every size, alignment, field offset and constant
//! below with what the C compiler produces, so a mismatch cannot slip through.
//!
//! Do not use this crate from games: use the safe `vf` crate.
#![allow(clippy::missing_safety_doc)]

use core::ffi::{c_char, c_void};
use core::marker::{PhantomData, PhantomPinned};

// ===================================================================================== basic types

macro_rules! opaque {
    ($($name:ident),*) => {$(
        #[repr(C)]
        pub struct $name {
            _private: [u8; 0],
            _marker: PhantomData<(*mut u8, PhantomPinned)>,
        }
    )*};
}
opaque!(VfEngine, VfWorld, VfSystemCtx, VfCmdCtx, VfJsonWriter);

pub type VfEntity = u64;
pub type VfComponentId = u32;
pub type VfResourceId = u32;
pub type VfSystemId = u32;
pub type VfPhaseId = u32;
pub type VfChannelId = u32;
pub type VfVoxelState = u32;
pub type VfStringId = u32;
pub type VfEventId = u32;
pub type VfTick = u64;
pub type VfJobHandle = u64;
pub type VfResult = u32;

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct VfStr {
    pub ptr: *const c_char,
    pub len: usize,
}

impl VfStr {
    pub const EMPTY: VfStr = VfStr { ptr: core::ptr::null(), len: 0 };

    /// Borrows a Rust string. The result is valid only as long as `s` is.
    pub const fn from_str(s: &str) -> VfStr {
        VfStr { ptr: s.as_ptr() as *const c_char, len: s.len() }
    }

    /// # Safety
    /// `ptr..ptr+len` must be valid UTF-8 that outlives the returned reference.
    pub unsafe fn as_str<'a>(&self) -> &'a str {
        if self.ptr.is_null() || self.len == 0 {
            return "";
        }
        // SAFETY: guaranteed by the caller; invalid UTF-8 is replaced by an empty string.
        let bytes = unsafe { core::slice::from_raw_parts(self.ptr as *const u8, self.len) };
        core::str::from_utf8(bytes).unwrap_or("")
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct VfIVec3 {
    pub x: i32,
    pub y: i32,
    pub z: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct VfVec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct VfDVec3 {
    pub x: f64,
    pub y: f64,
    pub z: f64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct VfIBox {
    pub min: VfIVec3,
    pub max: VfIVec3,
}

// ===================================================================================== constants

pub const VF_ABI_MAJOR: u32 = 0;
pub const VF_ABI_MINOR: u32 = 25;

pub const VF_OK: VfResult = 0;
pub const VF_ERR_UNKNOWN: VfResult = 1;
pub const VF_ERR_INVALID_ARG: VfResult = 2;
pub const VF_ERR_INVALID_HANDLE: VfResult = 3;
pub const VF_ERR_WRONG_PHASE: VfResult = 4;
pub const VF_ERR_NOT_FOUND: VfResult = 5;
pub const VF_ERR_ALREADY_EXISTS: VfResult = 6;
pub const VF_ERR_OUT_OF_MEMORY: VfResult = 7;
pub const VF_ERR_BUFFER_TOO_SMALL: VfResult = 8;
pub const VF_ERR_SCHEMA_MISMATCH: VfResult = 9;
pub const VF_ERR_ABI_MISMATCH: VfResult = 10;
pub const VF_ERR_NOT_LOADED: VfResult = 11;
pub const VF_ERR_CANCELLED: VfResult = 12;
pub const VF_ERR_GAME_PANIC: VfResult = 13;
pub const VF_ERR_VALIDATION: VfResult = 14;
pub const VF_ERR_NOT_IMPLEMENTED: VfResult = 15;

pub const VF_FIELD_BOOL: u32 = 1;
pub const VF_FIELD_U8: u32 = 2;
pub const VF_FIELD_U16: u32 = 3;
pub const VF_FIELD_U32: u32 = 4;
pub const VF_FIELD_U64: u32 = 5;
pub const VF_FIELD_I8: u32 = 6;
pub const VF_FIELD_I16: u32 = 7;
pub const VF_FIELD_I32: u32 = 8;
pub const VF_FIELD_I64: u32 = 9;
pub const VF_FIELD_F32: u32 = 10;
pub const VF_FIELD_F64: u32 = 11;
pub const VF_FIELD_ENTITY: u32 = 12;
pub const VF_FIELD_STRING_ID: u32 = 13;
pub const VF_FIELD_IVEC3: u32 = 14;
pub const VF_FIELD_VEC3: u32 = 15;
pub const VF_FIELD_DVEC3: u32 = 16;
pub const VF_FIELD_IBOX: u32 = 17;
pub const VF_FIELD_TICK: u32 = 18;
pub const VF_FIELD_VOXEL_STATE: u32 = 19;
pub const VF_FIELD_REGISTRY_ID: u32 = 20;
pub const VF_FIELD_STRUCT: u32 = 21;

pub const VF_TYPE_FLAG_REPLICATED: u32 = 0x1;
pub const VF_TYPE_FLAG_NO_SAVE: u32 = 0x2;
pub const VF_TYPE_FLAG_TAG: u32 = 0x4;

pub const VF_ACCESS_READ: u32 = 1;
pub const VF_ACCESS_WRITE: u32 = 2;
pub const VF_ACCESS_OPTIONAL_READ: u32 = 3;
pub const VF_ACCESS_OPTIONAL_WRITE: u32 = 4;
pub const VF_ACCESS_WITH: u32 = 5;
pub const VF_ACCESS_WITHOUT: u32 = 6;
/// v0.4: random access via `components_get`; no column, no filter.
pub const VF_ACCESS_LOOKUP: u32 = 7;

pub const VF_SYSTEM_FLAG_MAIN_THREAD: u32 = 0x1;
pub const VF_SYSTEM_FLAG_EXCLUSIVE: u32 = 0x2;
pub const VF_SYSTEM_FLAG_VOXEL_READ: u32 = 0x4;
pub const VF_SYSTEM_FLAG_VOXEL_EDIT: u32 = 0x8;

pub const VF_PHASE_BEGIN_TICK: VfPhaseId = 1;
pub const VF_PHASE_PRE_TICK: VfPhaseId = 2;
pub const VF_PHASE_TICK: VfPhaseId = 3;
pub const VF_PHASE_POST_TICK: VfPhaseId = 4;
pub const VF_PHASE_WORLD_UPDATE: VfPhaseId = 5;
pub const VF_PHASE_END_TICK: VfPhaseId = 6;

pub const VF_CMD_KIND_COMMAND: u32 = 1;
pub const VF_CMD_KIND_QUERY: u32 = 2;

pub const VF_CMD_FLAG_AI_EXPOSED: u32 = 0x01;
pub const VF_CMD_FLAG_DEV_ONLY: u32 = 0x02;
pub const VF_CMD_FLAG_CHEAT: u32 = 0x04;
pub const VF_CMD_FLAG_UNDOABLE: u32 = 0x08;
pub const VF_CMD_FLAG_REQUIRES_PAUSE: u32 = 0x10;
pub const VF_CMD_FLAG_LONG_RUNNING: u32 = 0x20;

pub const VF_COST_CHEAP: u32 = 1;
pub const VF_COST_MEDIUM: u32 = 2;
pub const VF_COST_EXPENSIVE: u32 = 3;

pub const VF_CHUNK_SIZE: u32 = 32;

pub const VF_CHANNEL_STORAGE_PALETTED: u32 = 1;
pub const VF_CHANNEL_STORAGE_DENSE: u32 = 2;
pub const VF_CHANNEL_STORAGE_SPARSE: u32 = 3;
pub const VF_CHANNEL_STORAGE_BITSET: u32 = 4;
pub const VF_CHANNEL_AUTHORITATIVE: u32 = 1;
pub const VF_CHANNEL_DERIVED: u32 = 2;
/// Id of `core:blocks`, the channel of voxel states.
pub const VF_CHANNEL_BLOCKS: VfChannelId = 0;

pub const VF_PRIORITY_CRITICAL: u32 = 0;
pub const VF_PRIORITY_HIGH: u32 = 1;
pub const VF_PRIORITY_NORMAL: u32 = 2;
pub const VF_PRIORITY_LOW: u32 = 3;
pub const VF_PRIORITY_IDLE: u32 = 4;

pub const VF_LOG_TRACE: u32 = 0;
pub const VF_LOG_DEBUG: u32 = 1;
pub const VF_LOG_INFO: u32 = 2;
pub const VF_LOG_WARN: u32 = 3;
pub const VF_LOG_ERROR: u32 = 4;

pub const VF_GAME_ENTRY_SYMBOL: &str = "vf_game_entry";

// ===================================================================================== engine resources

pub const VF_RESOURCE_SIM_TIME: &str = "core:time";

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfSimTime {
    pub tick: VfTick,
    pub dt: f32,
    pub speed: f32,
    pub paused: u32,
    pub tick_rate: u32,
}

pub const VF_RESOURCE_DAY: &str = "core:day";
pub const VF_RESOURCE_WEATHER: &str = "core:weather";
pub const VF_EVENT_LIGHTNING: &str = "core:lightning";
pub const VF_COMPONENT_LIGHT: &str = "core:light";
pub const VF_COMPONENT_ANIM_OVER: &str = "core:anim_over";
pub const VF_COMPONENT_TINT: &str = "core:tint";
pub const VF_COMPONENT_SHAKE: &str = "core:shake";
pub const VF_LIGHT_MAX_RADIUS: f32 = 14.0;
pub const VF_FALLS_NONE: u32 = 0;
pub const VF_RESOURCE_SAVES: &str = "core:saves";
pub const VF_SAVES_SHOWN: usize = 24;

/// The worlds of the player, for the screens of a menu; not part of the world.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfSaves {
    /// The last played first.
    pub id: [VfStringId; VF_SAVES_SHOWN],
    pub title: [VfStringId; VF_SAVES_SHOWN],
    /// What the game wrote about it.
    pub note: [VfStringId; VF_SAVES_SHOWN],
    /// Local time.
    pub saved: [VfStringId; VF_SAVES_SHOWN],
    /// For `<img>`; 0: none.
    pub picture: [VfStringId; VF_SAVES_SHOWN],
    /// Of play.
    pub minutes: [u32; VF_SAVES_SHOWN],
    /// 0: the files are damaged.
    pub playable: [u32; VF_SAVES_SHOWN],
    /// 1: `saves.restore` can bring it back.
    pub backup: [u32; VF_SAVES_SHOWN],
    /// Rows in use.
    pub count: u32,
    /// The world that is played; 0: none.
    pub opened: VfStringId,
    /// Of the last `saves.*`; 0: none.
    pub error: VfStringId,
    pub changes: u32,
}

pub const VF_FALLS_RAIN: u32 = 1;
pub const VF_FALLS_SNOW: u32 = 2;

/// The weather of the world; read-only for games.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfWeather {
    /// Metres the clouds have gone.
    pub drift_x: f64,
    pub drift_z: f64,
    /// `"pack:rain"`; 0: none.
    pub now: VfStringId,
    /// 1: it changes by itself.
    pub on: u32,
    /// 0..1, like the next ones.
    pub clouds: f32,
    /// Snow where the biome has it.
    pub rain: f32,
    pub fog: f32,
    /// What lies under the open sky.
    pub wet: f32,
    /// Where it blows to, strength 0..1.
    pub wind_x: f32,
    pub wind_z: f32,
    /// Seconds until the next one, with `on`.
    pub left: f32,
    pub changes: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct VfWeatherAt {
    pub amount: f32,
    pub falls: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfLightning {
    pub pos: VfDVec3,
    pub power: f32,
    pub pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfAnimOver {
    pub clip: u32,
    pub speed: f32,
    pub fade: f32,
    pub restart: u32,
    pub playing: u32,
    pub time: f32,
    pub from: u32,
    pub from_time: f32,
    pub blend: f32,
    pub finished: u32,
    pub bone: u32,
    pub turn: VfVec3,
    pub turned: VfVec3,
    pub turned_before: VfVec3,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfPointQuery {
    pub entity: u64,
    pub bone: u32,
    pub offset: VfVec3,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfTint {
    /// 0xRRGGBB.
    pub rgb: u32,
    pub amount: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfShake {
    pub amount: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfPointLight {
    pub color: VfVec3,
    pub radius: f32,
    pub offset: VfVec3,
    pub flicker: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfDay {
    /// 0..24.
    pub hour: f64,
    /// Grows at midnight.
    pub day: u32,
    /// 0: the clock stands, the light does not depend on it.
    pub on: u32,
    /// Seconds in a day.
    pub length: f32,
    /// 0 at night .. 1 by day; 1 while off.
    pub daylight: f32,
}

// ===================================================================================== entities in the world

pub const VF_COMPONENT_TRANSFORM: &str = "core:transform";
pub const VF_COMPONENT_VELOCITY: &str = "core:velocity";
pub const VF_COMPONENT_MODEL: &str = "core:model";
pub const VF_COMPONENT_VARIANT: &str = "core:variant";
pub const VF_VARIANT_SHOW: usize = 24;
pub const VF_VARIANT_TINTS: usize = 12;
pub const VF_COMPONENT_ANIM: &str = "core:anim";
pub const VF_COMPONENT_ATTACH: &str = "core:attach";
pub const VF_COMPONENT_PERSISTENT: &str = "core:persistent";
pub const VF_COMPONENT_AWAKE: &str = "core:awake";
pub const VF_COMPONENT_BODY: &str = "core:body";
pub const VF_COMPONENT_LOOK: &str = "core:look";
pub const VF_COMPONENT_VIEW_MODEL: &str = "core:view_model";
pub const VF_EVENT_CLIP: &str = "core:clip_event";
pub const VF_EVENT_SOUND: &str = "core:sound";
pub const VF_COMPONENT_EMITTER: &str = "core:emitter";
pub const VF_EVENT_BURST: &str = "core:burst";
pub const VF_EVENT_CHUNK_LOADED: &str = "core:chunk_loaded";
pub const VF_EVENT_CHUNK_UNLOADED: &str = "core:chunk_unloaded";
pub const VF_EVENT_WOKE: &str = "core:woke";
pub const VF_COMPONENT_MIND: &str = "core:mind";
pub const VF_COMPONENT_SIDE: &str = "core:side";
pub const VF_EVENT_NOISE: &str = "core:noise";
pub const VF_EVENT_SCARE: &str = "core:scare";
pub const VF_EVENT_SPAWNED: &str = "core:spawned";
pub const VF_MIND_SEES: u32 = 2;
pub const VF_MIND_HEARS: u32 = 4;
pub const VF_MIND_CLOSE: u32 = 8;
pub const VF_MIND_OFF: u32 = 256;
pub const VF_COMPONENT_PARTICLES: &str = "core:particles";
pub const VF_COMPONENT_WALK: &str = "core:walk";
pub const VF_WALK_IDLE: u32 = 0;
pub const VF_WALK_SEARCHING: u32 = 1;
pub const VF_WALK_WALKING: u32 = 2;
pub const VF_WALK_ARRIVED: u32 = 3;
pub const VF_WALK_NO_WAY: u32 = 4;
pub const VF_NEAR_MAX_RADIUS: f32 = 256.0;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfTransform {
    pub pos: VfDVec3,
    pub rot: VfVec3,
    pub scale: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfVelocity {
    pub linear: VfVec3,
    pub turn: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfModelRef {
    pub model: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfVariant {
    pub show: [u32; VF_VARIANT_SHOW],
    pub slot: [u32; VF_VARIANT_TINTS],
    pub rgb: [u32; VF_VARIANT_TINTS],
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfAnim {
    pub clip: u32,
    pub speed: f32,
    pub fade: f32,
    pub restart: u32,
    pub playing: u32,
    pub time: f32,
    pub from: u32,
    pub from_time: f32,
    pub blend: f32,
    pub finished: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfAttach {
    pub to: u64,
    pub bone: u32,
    pub offset: VfVec3,
    pub rot: VfVec3,
    pub scale: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfPersistent {
    pub number: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfChunkEvent {
    pub chunk: VfIVec3,
    pub fresh: u32,
    pub slept: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfWoke {
    pub who: u64,
    pub slept: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfMind {
    pub target: u64,
    pub known: VfDVec3,
    pub home: VfDVec3,
    pub dice: u64,
    pub kind: u32,
    pub doing: u32,
    pub since: f32,
    pub scared: f32,
    pub time: f32,
    pub wait: f32,
    pub think: u32,
    pub flags: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfSide {
    pub side: u32,
    pub visible: f32,
    pub loud: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfNoise {
    pub pos: VfDVec3,
    pub who: u64,
    pub loud: f32,
    pub pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfScare {
    pub who: u64,
    pub from: u64,
    pub seconds: f32,
    pub pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfSpawned {
    pub who: u64,
    pub kind: u32,
    pub natural: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfClipEvent {
    pub who: u64,
    pub name: u32,
    pub clip: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfSound {
    pub pos: VfDVec3,
    pub at: VfEntity,
    pub sound: VfStringId,
    pub volume: f32,
    pub pitch: f32,
    pub pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfEmitter {
    pub sound: VfStringId,
    pub volume: f32,
    pub pitch: f32,
}

/// A voxel of a blueprint that leaves the world as it is.
pub const VF_BLUEPRINT_KEEP: u32 = 0xFFFF_FFFF;

/// A named place in a building of the terrain. `facing`: 0..5, north, east, south, west, up, down.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfSiteMarker {
    pub name: VfStringId,
    pub site: VfStringId,
    pub pos: VfIVec3,
    pub facing: u32,
}

/// Light at a voxel, 0..15 each: of the sky and of lamps.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct VfLight {
    pub sky: u8,
    pub r: u8,
    pub g: u8,
    pub b: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfBurst {
    pub pos: VfDVec3,
    pub at: VfEntity,
    pub dir: VfVec3,
    pub particles: VfStringId,
    pub state: VfVoxelState,
    pub amount: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfParticles {
    pub particles: VfStringId,
    pub amount: f32,
    pub offset: VfVec3,
    pub state: VfVoxelState,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfWalk {
    pub goal: VfDVec3,
    pub speed: f32,
    pub near: f32,
    pub jump: f32,
    pub drop: f32,
    pub turn: f32,
    pub on: u32,
    pub state: u32,
    pub pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfNearQuery {
    pub center: VfDVec3,
    pub radius: f32,
    pub max: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfNearHit {
    pub entity: u64,
    pub distance: f32,
    pub pad: u32,
}

pub const VF_BODY_GROUND: u32 = 0x01;
pub const VF_BODY_WALL: u32 = 0x02;
pub const VF_BODY_CEILING: u32 = 0x04;
pub const VF_BODY_CLIMB: u32 = 0x08;
pub const VF_BODY_FLUID: u32 = 0x10;
pub const VF_BODY_WAITING: u32 = 0x20;
pub const VF_BODY_CAREFUL: u32 = 0x100;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfBody {
    pub width: f32,
    pub height: f32,
    pub step: f32,
    pub gravity: f32,
    pub climb: f32,
    pub flags: u32,
    pub landed: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfLook {
    pub yaw: f32,
    pub pitch: f32,
    pub eye: f32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfViewModel {
    pub of: VfEntity,
}

pub const VF_COMPONENT_MARK: &str = "core:mark";
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfMark {
    pub voxel: VfIVec3,
    pub on: u32,
    pub cracks: f32,
}

pub const VF_VOXEL_SOLID: u32 = 0x1;
pub const VF_VOXEL_FLUID: u32 = 0x2;
pub const VF_VOXEL_USE: u32 = 0x4;
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfVoxelInfo {
    pub kind: VfStringId,
    pub hardness: f32,
    pub flags: u32,
}

pub const VF_RAY_BLOCKS: u32 = 0x1;
pub const VF_RAY_ENTITIES: u32 = 0x2;
pub const VF_RAY_MAX_DISTANCE: f32 = 256.0;
pub const VF_RAY_HIT_NONE: u32 = 0;
pub const VF_RAY_HIT_BLOCK: u32 = 1;
pub const VF_RAY_HIT_ENTITY: u32 = 2;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfRayQuery {
    pub origin: VfDVec3,
    pub dir: VfVec3,
    pub max: f32,
    pub ignore: u64,
    pub flags: u32,
    pub pad: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VfRayHit {
    pub entity: u64,
    pub voxel: VfIVec3,
    pub state: u32,
    pub kind: u32,
    pub face: u32,
    pub distance: f32,
    pub pad: u32,
}

// ===================================================================================== input and modes

pub const VF_ACTION_BUTTON: u32 = 0;
pub const VF_ACTION_MOTION: u32 = 1;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfActionDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub kind: u32,
    pub keys: *const VfStr,
    pub key_count: u32,
    pub modes: *const VfStr,
    pub mode_count: u32,
    pub command: VfStr,
    pub command_args_json: VfStr,
    pub doc: VfStr,
}

pub const VF_ACTION_DOWN: u32 = 0x1;
pub const VF_ACTION_PRESSED: u32 = 0x2;
pub const VF_ACTION_RELEASED: u32 = 0x4;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfActionState {
    pub name: VfStr,
    pub x: f32,
    pub y: f32,
    pub flags: u32,
    pub pad: u32,
}

pub const VF_MODE_CAPTURE_MOUSE: u32 = 0x1;
pub const VF_MODE_PAUSE: u32 = 0x2;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfModeDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub flags: u32,
    pub doc: VfStr,
}

// ===================================================================================== reflection

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfFieldDesc {
    pub name: VfStr,
    pub r#type: u32,
    pub offset: u32,
    pub array_len: u32,
    pub flags: u32,
    pub doc: VfStr,
    pub registry_name: VfStr,
    pub renamed_from: VfStr,
    pub nested: *const VfTypeDesc,
    pub default_value: *const c_void,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfTypeDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub version: u32,
    pub size: u32,
    pub align: u32,
    pub flags: u32,
    pub fields: *const VfFieldDesc,
    pub field_count: u32,
    pub doc: VfStr,
}

// ===================================================================================== systems

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct VfTermDesc {
    pub component: VfComponentId,
    pub access: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct VfResourceAccess {
    pub resource: VfResourceId,
    pub access: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfIter {
    pub count: u32,
    pub column_count: u32,
    pub entities: *const VfEntity,
    pub columns: *const *mut c_void,
    pub tick: VfTick,
    pub dt: f32,
    pub lod: u32,
}

pub type VfSystemFn =
    Option<unsafe extern "C" fn(ctx: *mut VfSystemCtx, it: *const VfIter, user: *mut c_void) -> VfResult>;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfSystemDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub phase: VfPhaseId,
    pub terms: *const VfTermDesc,
    pub term_count: u32,
    pub resources: *const VfResourceAccess,
    pub resource_count: u32,
    pub every_n_ticks: u32,
    pub flags: u32,
    pub run_after: *const VfStr,
    pub run_after_count: u32,
    pub run_before: *const VfStr,
    pub run_before_count: u32,
    pub mode: VfStr,
    pub grain: u32,
    pub r#fn: VfSystemFn,
    pub user: *mut c_void,
}

// ===================================================================================== commands

pub type VfCmdValidateFn =
    Option<unsafe extern "C" fn(ctx: *mut VfCmdCtx, args: *const c_void, user: *mut c_void) -> VfResult>;
pub type VfCmdApplyFn = Option<
    unsafe extern "C" fn(
        ctx: *mut VfCmdCtx,
        args: *const c_void,
        out: *mut VfJsonWriter,
        user: *mut c_void,
    ) -> VfResult,
>;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfCommandDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub kind: u32,
    pub flags: u32,
    pub cost_hint: u32,
    pub doc: VfStr,
    pub example_json: VfStr,
    pub args_type: *const VfTypeDesc,
    pub result_schema_json: VfStr,
    pub validate: VfCmdValidateFn,
    pub apply: VfCmdApplyFn,
    pub user: *mut c_void,
}

// ===================================================================================== voxels

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfChannelDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub element_bits: u32,
    pub storage: u32,
    pub persistence: u32,
    pub default_value: u32,
    pub flags: u32,
    pub doc: VfStr,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct VfVoxelEdit {
    pub pos: VfIVec3,
    pub channel: VfChannelId,
    pub value: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct VfVoxelChange {
    pub pos: VfIVec3,
    pub channel: VfChannelId,
    pub old_value: u32,
    pub new_value: u32,
}

pub type VfVoxelChangeFn = Option<
    unsafe extern "C" fn(
        ctx: *mut VfSystemCtx,
        changes: *const VfVoxelChange,
        count: u32,
        user: *mut c_void,
    ) -> VfResult,
>;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfVoxelSubscriptionDesc {
    pub struct_size: u32,
    pub name: VfStr,
    pub channels: *const VfChannelId,
    pub channel_count: u32,
    pub phase: VfPhaseId,
    pub r#fn: VfVoxelChangeFn,
    pub user: *mut c_void,
}

// ===================================================================================== jobs

pub type VfJobFn = Option<unsafe extern "C" fn(user: *mut c_void)>;
pub type VfParallelForFn = Option<unsafe extern "C" fn(begin: u32, end: u32, user: *mut c_void)>;

// ===================================================================================== engine API

type E = *mut VfEngine;
type Ctx = *mut VfSystemCtx;
type Jw = *mut VfJsonWriter;

/// Engine -> game function table. `None` = not implemented in this engine build (v0.x).
#[repr(C)]
pub struct VfEngineApi {
    pub struct_size: u32,
    pub abi_major: u32,
    pub abi_minor: u32,

    pub last_error: Option<unsafe extern "C" fn(E) -> VfStr>,
    pub log: Option<unsafe extern "C" fn(E, u32, VfStr, VfStr, u32, VfStr)>,
    pub profile_begin: Option<unsafe extern "C" fn(E, VfStr, VfStr, u32) -> u64>,
    pub profile_end: Option<unsafe extern "C" fn(E, u64)>,
    pub profile_plot: Option<unsafe extern "C" fn(E, VfStr, f64)>,

    pub mem_alloc: Option<unsafe extern "C" fn(usize, usize, u32) -> *mut c_void>,
    pub mem_free: Option<unsafe extern "C" fn(*mut c_void, usize, usize, u32)>,
    pub frame_alloc: Option<unsafe extern "C" fn(Ctx, usize, usize) -> *mut c_void>,

    pub string_intern: Option<unsafe extern "C" fn(E, VfStr) -> VfStringId>,
    pub string_get: Option<unsafe extern "C" fn(E, VfStringId) -> VfStr>,

    pub component_register:
        Option<unsafe extern "C" fn(E, *const VfTypeDesc, *mut VfComponentId) -> VfResult>,
    pub resource_register:
        Option<unsafe extern "C" fn(E, *const VfTypeDesc, *const c_void, *mut VfResourceId) -> VfResult>,
    pub phase_register: Option<unsafe extern "C" fn(E, VfStr, VfPhaseId, *mut VfPhaseId) -> VfResult>,
    pub system_register: Option<unsafe extern "C" fn(E, *const VfSystemDesc, *mut VfSystemId) -> VfResult>,
    pub command_register: Option<unsafe extern "C" fn(E, *const VfCommandDesc) -> VfResult>,
    pub channel_register: Option<unsafe extern "C" fn(E, *const VfChannelDesc, *mut VfChannelId) -> VfResult>,
    pub voxel_subscribe: Option<unsafe extern "C" fn(E, *const VfVoxelSubscriptionDesc) -> VfResult>,
    pub content_schema_register: Option<unsafe extern "C" fn(E, VfStr, *const VfTypeDesc) -> VfResult>,

    pub voxel_state_lookup: Option<unsafe extern "C" fn(E, VfStr, *mut VfVoxelState) -> VfResult>,
    pub registry_lookup: Option<unsafe extern "C" fn(E, VfStr, VfStr, *mut u32) -> VfResult>,

    pub ctx_world: Option<unsafe extern "C" fn(Ctx) -> *mut VfWorld>,
    pub ctx_rng_u64: Option<unsafe extern "C" fn(Ctx, u32) -> u64>,
    pub resource_get: Option<unsafe extern "C" fn(Ctx, VfResourceId, *mut *mut c_void) -> VfResult>,

    pub entities_spawn: Option<
        unsafe extern "C" fn(
            Ctx,
            *const VfComponentId,
            u32,
            *const *const c_void,
            u32,
            *mut VfEntity,
        ) -> VfResult,
    >,
    pub entities_destroy: Option<unsafe extern "C" fn(Ctx, *const VfEntity, u32) -> VfResult>,
    pub components_set:
        Option<unsafe extern "C" fn(Ctx, VfComponentId, *const VfEntity, *const c_void, u32) -> VfResult>,
    pub components_remove: Option<unsafe extern "C" fn(Ctx, VfComponentId, *const VfEntity, u32) -> VfResult>,
    pub components_get: Option<
        unsafe extern "C" fn(Ctx, VfComponentId, *const VfEntity, *mut c_void, *mut u8, u32) -> VfResult,
    >,

    pub voxels_read_box: Option<unsafe extern "C" fn(Ctx, VfIBox, VfChannelId, *mut u32, usize) -> VfResult>,
    pub voxels_read_points:
        Option<unsafe extern "C" fn(Ctx, VfChannelId, *const VfIVec3, *mut u32, u32) -> VfResult>,
    pub voxels_edit: Option<unsafe extern "C" fn(Ctx, *const VfVoxelEdit, u32) -> VfResult>,
    pub voxels_fill_box: Option<unsafe extern "C" fn(Ctx, VfIBox, VfChannelId, u32) -> VfResult>,
    pub voxels_raycast: Option<
        unsafe extern "C" fn(
            Ctx,
            *const VfDVec3,
            *const VfVec3,
            *const f32,
            u32,
            *mut VfIVec3,
            *mut u8,
            *mut u8,
        ) -> VfResult,
    >,

    pub command_submit: Option<unsafe extern "C" fn(E, VfStr, *const c_void) -> VfResult>,
    pub command_submit_json: Option<unsafe extern "C" fn(E, VfStr, VfStr) -> VfResult>,
    pub cmd_ctx_world: Option<unsafe extern "C" fn(*mut VfCmdCtx) -> *mut VfWorld>,
    pub cmd_ctx_as_system: Option<unsafe extern "C" fn(*mut VfCmdCtx) -> Ctx>,

    pub json_begin_object: Option<unsafe extern "C" fn(Jw)>,
    pub json_end_object: Option<unsafe extern "C" fn(Jw)>,
    pub json_begin_array: Option<unsafe extern "C" fn(Jw)>,
    pub json_end_array: Option<unsafe extern "C" fn(Jw)>,
    pub json_key: Option<unsafe extern "C" fn(Jw, VfStr)>,
    pub json_string: Option<unsafe extern "C" fn(Jw, VfStr)>,
    pub json_i64: Option<unsafe extern "C" fn(Jw, i64)>,
    pub json_f64: Option<unsafe extern "C" fn(Jw, f64)>,
    pub json_bool: Option<unsafe extern "C" fn(Jw, bool)>,
    pub json_null: Option<unsafe extern "C" fn(Jw)>,
    pub json_component: Option<unsafe extern "C" fn(Jw, VfComponentId, *const c_void) -> VfResult>,

    pub job_spawn: Option<unsafe extern "C" fn(E, u32, VfJobFn, *mut c_void) -> VfJobHandle>,
    pub job_wait: Option<unsafe extern "C" fn(E, VfJobHandle)>,
    pub parallel_for: Option<unsafe extern "C" fn(Ctx, u32, u32, VfParallelForFn, *mut c_void)>,

    pub mode_register: Option<unsafe extern "C" fn(E, VfStr, VfStr, VfStr, VfStr) -> VfResult>,

    // --- v0.2 ---
    pub resource_find: Option<unsafe extern "C" fn(E, VfStr, u32, *mut VfResourceId) -> VfResult>,
    pub error_set: Option<unsafe extern "C" fn(E, VfStr)>,

    // --- v0.3 ---
    pub component_find: Option<unsafe extern "C" fn(E, VfStr, u32, *mut VfComponentId) -> VfResult>,

    // --- v0.5 ---
    pub event_register: Option<unsafe extern "C" fn(E, *const VfTypeDesc, u32, *mut VfEventId) -> VfResult>,
    pub event_find: Option<unsafe extern "C" fn(E, VfStr, u32, *mut VfEventId) -> VfResult>,
    pub events_send: Option<unsafe extern "C" fn(Ctx, VfEventId, *const c_void, u32) -> VfResult>,
    pub events_read: Option<unsafe extern "C" fn(Ctx, VfEventId, *mut *const c_void, *mut u32) -> VfResult>,

    // --- v0.7 ---
    pub entities_near: Option<
        unsafe extern "C" fn(
            Ctx,
            *const VfNearQuery,
            u32,
            *const VfComponentId,
            u32,
            *mut VfNearHit,
            u32,
            *mut u32,
        ) -> VfResult,
    >,
    pub entities_by_number: Option<unsafe extern "C" fn(Ctx, *const u64, u32, *mut VfEntity) -> VfResult>,

    // --- v0.8 ---
    pub rays_cast: Option<unsafe extern "C" fn(Ctx, *const VfRayQuery, u32, *mut VfRayHit) -> VfResult>,
    pub mode_define: Option<unsafe extern "C" fn(E, *const VfModeDesc) -> VfResult>,
    pub action_register: Option<unsafe extern "C" fn(E, *const VfActionDesc) -> VfResult>,
    pub input_read: Option<unsafe extern "C" fn(Ctx, *mut *const VfActionState, *mut u32) -> VfResult>,

    // --- v0.11 ---
    pub content_rows: Option<
        unsafe extern "C" fn(E, VfStr, u32, *mut *const c_void, *mut *const VfStringId, *mut u32) -> VfResult,
    >,

    // --- v0.12 ---
    pub voxels_info: Option<unsafe extern "C" fn(E, *const u32, u32, *mut VfVoxelInfo) -> VfResult>,
    // v0.16
    pub voxels_light:
        Option<unsafe extern "C" fn(*mut VfSystemCtx, *const VfIVec3, *mut VfLight, u32) -> VfResult>,
    // v0.19
    pub blueprint_read:
        Option<unsafe extern "C" fn(E, VfStr, u32, *mut VfIVec3, *mut i32, *mut u32, usize) -> VfResult>,
    pub site_markers: Option<unsafe extern "C" fn(E, VfIBox, *mut VfSiteMarker, u32, *mut u32) -> VfResult>,
    // v0.20
    pub voxels_weather:
        Option<unsafe extern "C" fn(*mut VfSystemCtx, *const VfIVec3, *mut VfWeatherAt, u32) -> VfResult>,
    // v0.21
    pub voxels_biomes: Option<unsafe extern "C" fn(E, *const VfIVec3, *mut VfStringId, u32) -> VfResult>,

    // v0.23
    pub entities_points:
        Option<unsafe extern "C" fn(Ctx, *const VfPointQuery, u32, *mut VfDVec3, *mut u8) -> VfResult>,
}

// ===================================================================================== game API

/// Game -> engine table, returned by the exported `vf_game_entry`.
#[repr(C)]
pub struct VfGameApi {
    pub struct_size: u32,
    pub abi_major: u32,
    pub abi_minor: u32,
    pub name: VfStr,
    pub version: VfStr,
    pub init: Option<unsafe extern "C" fn(E, *const VfEngineApi, bool) -> VfResult>,
    pub before_reload: Option<unsafe extern "C" fn(E) -> VfResult>,
    pub shutdown: Option<unsafe extern "C" fn(E)>,
}

pub type VfGameEntryFn = Option<unsafe extern "C" fn(abi_major: u32, abi_minor: u32) -> *const VfGameApi>;

// ===================================================================================== layout dump

/// Same output format as `engine/tests/api_layout_dump.c`; compared by `cargo xtask check-api`.
pub mod layout {
    use super::*;
    use core::fmt::Write;
    use core::mem::{align_of, offset_of, size_of};

    macro_rules! s {
        ($out:ident, $t:ident { $($f:ident),* $(,)? }) => {{
            let _ = writeln!($out, "S {} {} {}", stringify!($t), size_of::<$t>(), align_of::<$t>());
            $(
                let _ = writeln!(
                    $out, "F {}.{} {}", stringify!($t), stringify!($f).trim_start_matches("r#"), offset_of!($t, $f)
                );
            )*
        }};
    }
    macro_rules! k {
        ($out:ident, $($k:ident),* $(,)?) => {$( let _ = writeln!($out, "K {} {}", stringify!($k), $k as u64); )*};
    }

    pub fn dump() -> String {
        let mut o = String::new();
        s!(o, VfStr { ptr, len });
        s!(o, VfIVec3 { x, y, z });
        s!(o, VfVec3 { x, y, z });
        s!(o, VfDVec3 { x, y, z });
        s!(o, VfIBox { min, max });
        s!(
            o,
            VfFieldDesc {
                name,
                r#type,
                offset,
                array_len,
                flags,
                doc,
                registry_name,
                renamed_from,
                nested,
                default_value
            }
        );
        s!(o, VfTypeDesc { struct_size, name, version, size, align, flags, fields, field_count, doc });
        s!(o, VfTermDesc { component, access });
        s!(o, VfResourceAccess { resource, access });
        s!(o, VfIter { count, column_count, entities, columns, tick, dt, lod });
        s!(
            o,
            VfSystemDesc {
                struct_size,
                name,
                phase,
                terms,
                term_count,
                resources,
                resource_count,
                every_n_ticks,
                flags,
                run_after,
                run_after_count,
                run_before,
                run_before_count,
                mode,
                grain,
                r#fn,
                user
            }
        );
        s!(
            o,
            VfCommandDesc {
                struct_size,
                name,
                kind,
                flags,
                cost_hint,
                doc,
                example_json,
                args_type,
                result_schema_json,
                validate,
                apply,
                user
            }
        );
        s!(
            o,
            VfChannelDesc {
                struct_size,
                name,
                element_bits,
                storage,
                persistence,
                default_value,
                flags,
                doc
            }
        );
        s!(o, VfVoxelEdit { pos, channel, value });
        s!(o, VfVoxelChange { pos, channel, old_value, new_value });
        s!(o, VfVoxelSubscriptionDesc { struct_size, name, channels, channel_count, phase, r#fn, user });
        s!(
            o,
            VfEngineApi {
                struct_size,
                abi_major,
                abi_minor,
                last_error,
                log,
                profile_begin,
                profile_end,
                profile_plot,
                mem_alloc,
                mem_free,
                frame_alloc,
                string_intern,
                string_get,
                component_register,
                resource_register,
                phase_register,
                system_register,
                command_register,
                channel_register,
                voxel_subscribe,
                content_schema_register,
                voxel_state_lookup,
                registry_lookup,
                ctx_world,
                ctx_rng_u64,
                resource_get,
                entities_spawn,
                entities_destroy,
                components_set,
                components_remove,
                components_get,
                voxels_read_box,
                voxels_read_points,
                voxels_edit,
                voxels_fill_box,
                voxels_raycast,
                command_submit,
                command_submit_json,
                cmd_ctx_world,
                cmd_ctx_as_system,
                json_begin_object,
                json_end_object,
                json_begin_array,
                json_end_array,
                json_key,
                json_string,
                json_i64,
                json_f64,
                json_bool,
                json_null,
                json_component,
                job_spawn,
                job_wait,
                parallel_for,
                mode_register,
                resource_find,
                error_set,
                component_find,
                event_register,
                event_find,
                events_send,
                events_read,
                entities_near,
                entities_by_number,
                rays_cast,
                mode_define,
                action_register,
                input_read,
                content_rows,
                voxels_info,
                voxels_light,
                blueprint_read,
                site_markers,
                voxels_weather,
                voxels_biomes,
                entities_points
            }
        );
        s!(o, VfSimTime { tick, dt, speed, paused, tick_rate });
        s!(o, VfDay { hour, day, on, length, daylight });
        s!(o, VfTransform { pos, rot, scale });
        s!(o, VfVelocity { linear, turn });
        s!(o, VfModelRef { model });
        s!(o, VfAnim { clip, speed, fade, restart, playing, time, from, from_time, blend, finished });
        s!(o, VfAttach { to, bone, offset, rot, scale });
        s!(o, VfPersistent { number });
        s!(o, VfClipEvent { who, name, clip });
        s!(o, VfChunkEvent { chunk, fresh, slept });
        s!(o, VfWoke { who, slept });
        s!(o, VfMind { target, known, home, dice, kind, doing, since, scared, time, wait, think, flags });
        s!(o, VfSide { side, visible, loud });
        s!(o, VfNoise { pos, who, loud, pad });
        s!(o, VfScare { who, from, seconds, pad });
        s!(o, VfSpawned { who, kind, natural });
        s!(o, VfSound { pos, at, sound, volume, pitch, pad });
        s!(o, VfWalk { goal, speed, near, jump, drop, turn, on, state, pad });
        s!(o, VfEmitter { sound, volume, pitch });
        s!(o, VfBurst { pos, at, dir, particles, state, amount });
        s!(o, VfParticles { particles, amount, offset, state });
        s!(o, VfNearQuery { center, radius, max });
        s!(o, VfNearHit { entity, distance, pad });
        s!(o, VfBody { width, height, step, gravity, climb, flags, landed });
        s!(o, VfLook { yaw, pitch, eye });
        s!(o, VfVariant { show, slot, rgb });
        s!(o, VfViewModel { of });
        s!(o, VfMark { voxel, on, cracks });
        s!(o, VfVoxelInfo { kind, hardness, flags });
        s!(o, VfWeather { drift_x, drift_z, now, on, clouds, rain, fog, wet, wind_x, wind_z, left, changes });
        s!(
            o,
            VfSaves {
                id,
                title,
                note,
                saved,
                picture,
                minutes,
                playable,
                backup,
                count,
                opened,
                error,
                changes
            }
        );
        s!(o, VfWeatherAt { amount, falls });
        s!(o, VfLightning { pos, power, pad });
        s!(
            o,
            VfAnimOver {
                clip,
                speed,
                fade,
                restart,
                playing,
                time,
                from,
                from_time,
                blend,
                finished,
                bone,
                turn,
                turned,
                turned_before
            }
        );
        s!(o, VfPointQuery { entity, bone, offset });
        s!(o, VfTint { rgb, amount });
        s!(o, VfShake { amount });
        s!(o, VfPointLight { color, radius, offset, flicker });
        s!(o, VfSiteMarker { name, site, pos, facing });
        s!(o, VfLight { sky, r, g, b });
        s!(o, VfRayQuery { origin, dir, max, ignore, flags, pad });
        s!(o, VfRayHit { entity, voxel, state, kind, face, distance, pad });
        s!(
            o,
            VfActionDesc {
                struct_size,
                name,
                kind,
                keys,
                key_count,
                modes,
                mode_count,
                command,
                command_args_json,
                doc
            }
        );
        s!(o, VfActionState { name, x, y, flags, pad });
        s!(o, VfModeDesc { struct_size, name, flags, doc });
        s!(o, VfGameApi { struct_size, abi_major, abi_minor, name, version, init, before_reload, shutdown });

        k!(o, VF_ABI_MAJOR, VF_ABI_MINOR);
        k!(o, VF_FALLS_NONE, VF_FALLS_RAIN, VF_FALLS_SNOW);
        k!(
            o,
            VF_MIND_SEES,
            VF_MIND_HEARS,
            VF_MIND_CLOSE,
            VF_MIND_OFF,
            VF_BODY_GROUND,
            VF_BODY_WALL,
            VF_BODY_CEILING,
            VF_BODY_CLIMB,
            VF_BODY_FLUID,
            VF_BODY_WAITING,
            VF_BODY_CAREFUL,
            VF_RAY_BLOCKS,
            VF_RAY_ENTITIES,
            VF_RAY_HIT_NONE,
            VF_RAY_HIT_BLOCK,
            VF_RAY_HIT_ENTITY,
            VF_ACTION_BUTTON,
            VF_ACTION_MOTION,
            VF_ACTION_DOWN,
            VF_ACTION_PRESSED,
            VF_ACTION_RELEASED,
            VF_MODE_CAPTURE_MOUSE,
            VF_MODE_PAUSE,
        );
        k!(
            o,
            VF_OK,
            VF_ERR_UNKNOWN,
            VF_ERR_INVALID_ARG,
            VF_ERR_INVALID_HANDLE,
            VF_ERR_WRONG_PHASE,
            VF_ERR_NOT_FOUND,
            VF_ERR_ALREADY_EXISTS,
            VF_ERR_OUT_OF_MEMORY,
            VF_ERR_BUFFER_TOO_SMALL,
            VF_ERR_SCHEMA_MISMATCH,
            VF_ERR_ABI_MISMATCH,
            VF_ERR_NOT_LOADED,
            VF_ERR_CANCELLED,
            VF_ERR_GAME_PANIC,
            VF_ERR_VALIDATION,
            VF_ERR_NOT_IMPLEMENTED
        );
        k!(
            o,
            VF_FIELD_BOOL,
            VF_FIELD_U8,
            VF_FIELD_U16,
            VF_FIELD_U32,
            VF_FIELD_U64,
            VF_FIELD_I8,
            VF_FIELD_I16,
            VF_FIELD_I32,
            VF_FIELD_I64,
            VF_FIELD_F32,
            VF_FIELD_F64,
            VF_FIELD_ENTITY,
            VF_FIELD_STRING_ID,
            VF_FIELD_IVEC3,
            VF_FIELD_VEC3,
            VF_FIELD_DVEC3,
            VF_FIELD_IBOX,
            VF_FIELD_TICK,
            VF_FIELD_VOXEL_STATE,
            VF_FIELD_REGISTRY_ID,
            VF_FIELD_STRUCT
        );
        k!(o, VF_TYPE_FLAG_REPLICATED, VF_TYPE_FLAG_NO_SAVE, VF_TYPE_FLAG_TAG);
        k!(
            o,
            VF_ACCESS_READ,
            VF_ACCESS_WRITE,
            VF_ACCESS_OPTIONAL_READ,
            VF_ACCESS_OPTIONAL_WRITE,
            VF_ACCESS_WITH,
            VF_ACCESS_WITHOUT,
            VF_ACCESS_LOOKUP
        );
        k!(
            o,
            VF_SYSTEM_FLAG_MAIN_THREAD,
            VF_SYSTEM_FLAG_EXCLUSIVE,
            VF_SYSTEM_FLAG_VOXEL_READ,
            VF_SYSTEM_FLAG_VOXEL_EDIT
        );
        k!(
            o,
            VF_PHASE_BEGIN_TICK,
            VF_PHASE_PRE_TICK,
            VF_PHASE_TICK,
            VF_PHASE_POST_TICK,
            VF_PHASE_WORLD_UPDATE,
            VF_PHASE_END_TICK
        );
        k!(o, VF_CMD_KIND_COMMAND, VF_CMD_KIND_QUERY);
        k!(
            o,
            VF_CMD_FLAG_AI_EXPOSED,
            VF_CMD_FLAG_DEV_ONLY,
            VF_CMD_FLAG_CHEAT,
            VF_CMD_FLAG_UNDOABLE,
            VF_CMD_FLAG_REQUIRES_PAUSE,
            VF_CMD_FLAG_LONG_RUNNING
        );
        k!(o, VF_COST_CHEAP, VF_COST_MEDIUM, VF_COST_EXPENSIVE);
        k!(o, VF_CHUNK_SIZE);
        k!(
            o,
            VF_CHANNEL_STORAGE_PALETTED,
            VF_CHANNEL_STORAGE_DENSE,
            VF_CHANNEL_STORAGE_SPARSE,
            VF_CHANNEL_STORAGE_BITSET,
            VF_CHANNEL_AUTHORITATIVE,
            VF_CHANNEL_DERIVED,
            VF_CHANNEL_BLOCKS
        );
        k!(o, VF_PRIORITY_CRITICAL, VF_PRIORITY_HIGH, VF_PRIORITY_NORMAL, VF_PRIORITY_LOW, VF_PRIORITY_IDLE);
        k!(o, VF_LOG_TRACE, VF_LOG_DEBUG, VF_LOG_INFO, VF_LOG_WARN, VF_LOG_ERROR);
        o
    }
}
