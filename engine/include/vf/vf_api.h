/*
 * vf_api.h — the ONLY public contract between the VoxForge engine (C++) and game modules (Rust).
 *
 * STATUS: DRAFT v0.5 — design sketch written alongside docs/architecture/02-cpp-rust-boundary.md.
 *         It will be refined during roadmap phases 0–3. Shape and rules matter more than exact names.
 *
 * Rules (see docs/rules/ffi.md):
 *   - Pure C11. No C++ types. Enums are uint32_t + #defines.
 *   - Tables and descriptors start with `struct_size`. Append-only within a major version.
 *   - Strings are VfStr (UTF-8, ptr+len, NOT NUL-terminated), borrowed for the duration of the call.
 *   - Pointers handed to callbacks (VfIter columns, views) are valid only inside that callback.
 *   - No exceptions or panics may cross this boundary. All functions return VfResult or are infallible.
 *   - Anything callable per entity or voxel has a batch form; prefer the batch form.
 */
#ifndef VF_API_H
#define VF_API_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VF_ABI_MAJOR 0u
#define VF_ABI_MINOR 25u

#if defined(_WIN32)
#define VF_DLL_EXPORT __declspec(dllexport)
#else
#define VF_DLL_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
#define VF_EXTERN_C extern "C"
extern "C" {
#else
#define VF_EXTERN_C
#endif

/* ===================================================================================== */
/* Basic types                                                                           */
/* ===================================================================================== */

typedef struct VfEngine VfEngine;         /* opaque: the engine instance                        */
typedef struct VfWorld VfWorld;           /* opaque: one simulated world (several may exist)    */
typedef struct VfSystemCtx VfSystemCtx;   /* opaque: context of a running system invocation     */
typedef struct VfCmdCtx VfCmdCtx;         /* opaque: context of a command/query invocation      */
typedef struct VfJsonWriter VfJsonWriter; /* opaque: streaming JSON writer for query results    */

typedef uint64_t VfEntity; /* 32-bit index | 32-bit generation. 0 = null entity              */
typedef uint32_t VfComponentId;
typedef uint32_t VfResourceId; /* resources are singleton components of a world                  */
typedef uint32_t VfSystemId;
typedef uint32_t VfPhaseId;
typedef uint32_t VfChannelId;  /* voxel channel                                                  */
typedef uint32_t VfVoxelState; /* runtime numeric id of a voxel state; NEVER persisted raw        */
typedef uint32_t VfStringId;   /* interned string                                                */
typedef uint32_t VfEventId;    /* v0.5: typed event channel                                      */
typedef uint64_t VfTick;
typedef uint64_t VfJobHandle;
typedef uint32_t VfResult;

typedef struct VfStr {
    const char* ptr;
    size_t len;
} VfStr;

typedef struct VfIVec3 {
    int32_t x, y, z;
} VfIVec3;
typedef struct VfVec3 {
    float x, y, z;
} VfVec3;
typedef struct VfDVec3 {
    double x, y, z;
} VfDVec3;
typedef struct VfIBox {
    VfIVec3 min;
    VfIVec3 max;
} VfIBox; /* min inclusive, max exclusive */

/* ----- Result codes ----- */
#define VF_OK                   0u
#define VF_ERR_UNKNOWN          1u
#define VF_ERR_INVALID_ARG      2u
#define VF_ERR_INVALID_HANDLE   3u /* stale entity, unloaded chunk, unknown id               */
#define VF_ERR_WRONG_PHASE      4u /* API call not allowed in the current phase              */
#define VF_ERR_NOT_FOUND        5u
#define VF_ERR_ALREADY_EXISTS   6u
#define VF_ERR_OUT_OF_MEMORY    7u
#define VF_ERR_BUFFER_TOO_SMALL 8u
#define VF_ERR_SCHEMA_MISMATCH  9u /* component layout changed and migration failed          */
#define VF_ERR_ABI_MISMATCH     10u
#define VF_ERR_NOT_LOADED       11u /* requested voxel region is not resident                 */
#define VF_ERR_CANCELLED        12u
#define VF_ERR_GAME_PANIC       13u /* returned by Rust trampolines after catch_unwind        */
#define VF_ERR_VALIDATION       14u /* command validation failed (message in last_error)      */
#define VF_ERR_NOT_IMPLEMENTED  15u /* feature exists in the ABI but not in this engine build */

/* NOTE (v0.x): a NULL function pointer in VfEngineApi means "not implemented in this engine build".
 * The safe Rust wrapper turns it into VF_ERR_NOT_IMPLEMENTED. From v1.0 every entry is non-NULL.   */

/* ===================================================================================== */
/* Reflection (schemas for components, resources, command args, content)                 */
/* ===================================================================================== */

#define VF_FIELD_BOOL        1u
#define VF_FIELD_U8          2u
#define VF_FIELD_U16         3u
#define VF_FIELD_U32         4u
#define VF_FIELD_U64         5u
#define VF_FIELD_I8          6u
#define VF_FIELD_I16         7u
#define VF_FIELD_I32         8u
#define VF_FIELD_I64         9u
#define VF_FIELD_F32         10u
#define VF_FIELD_F64         11u
#define VF_FIELD_ENTITY      12u
#define VF_FIELD_STRING_ID   13u
#define VF_FIELD_IVEC3       14u
#define VF_FIELD_VEC3        15u
#define VF_FIELD_DVEC3       16u
#define VF_FIELD_IBOX        17u
#define VF_FIELD_TICK        18u
#define VF_FIELD_VOXEL_STATE 19u
#define VF_FIELD_REGISTRY_ID 20u /* typed id into a content registry; see registry_name      */
#define VF_FIELD_STRUCT      21u /* nested type; see nested                                  */

#define VF_TYPE_FLAG_REPLICATED 0x1u /* sent over network (future)                           */
#define VF_TYPE_FLAG_NO_SAVE    0x2u /* derived/transient, not persisted                     */
#define VF_TYPE_FLAG_TAG        0x4u /* zero-sized tag component                             */

typedef struct VfTypeDesc VfTypeDesc;

typedef struct VfFieldDesc {
    VfStr name;         /* stable identity for save migration (matched by name)     */
    uint32_t type;      /* VF_FIELD_*                                               */
    uint32_t offset;    /* byte offset inside the struct                            */
    uint32_t array_len; /* 1 for scalars, N for fixed arrays                        */
    uint32_t flags;
    VfStr doc;
    VfStr registry_name;       /* v0.11: a string that names a row there, see content_rows */
    VfStr renamed_from;        /* optional previous name, for migration                    */
    const VfTypeDesc* nested;  /* for VF_FIELD_STRUCT                                      */
    const void* default_value; /* optional pointer to array_len elements; NULL = zero      */
} VfFieldDesc;

struct VfTypeDesc {
    uint32_t struct_size; /* sizeof(VfTypeDesc)                                       */
    VfStr name;           /* "namespace:snake_name", e.g. "mygame:needs"              */
    uint32_t version;
    uint32_t size;
    uint32_t align;
    uint32_t flags; /* VF_TYPE_FLAG_*                                           */
    const VfFieldDesc* fields;
    uint32_t field_count;
    VfStr doc;
};

/* ===================================================================================== */
/* Systems                                                                               */
/* ===================================================================================== */

#define VF_ACCESS_READ           1u
#define VF_ACCESS_WRITE          2u
#define VF_ACCESS_OPTIONAL_READ  3u /* column may be NULL in a given table                    */
#define VF_ACCESS_OPTIONAL_WRITE 4u
#define VF_ACCESS_WITH           5u /* filter only, no column                                 */
#define VF_ACCESS_WITHOUT        6u /* filter only, no column                                 */
#define VF_ACCESS_LOOKUP         7u /* v0.4: random access via components_get; no column, no filter */

typedef struct VfTermDesc {
    VfComponentId component;
    uint32_t access; /* VF_ACCESS_*                                              */
} VfTermDesc;

typedef struct VfResourceAccess {
    VfResourceId resource;
    uint32_t access; /* VF_ACCESS_READ or VF_ACCESS_WRITE                        */
} VfResourceAccess;

/* Iteration over ONE archetype table (or a sub-range of it). The engine invokes a system once
 * per table chunk, never once per entity. Column pointers are valid only during the call.     */
typedef struct VfIter {
    uint32_t count;           /* number of rows                                           */
    uint32_t column_count;    /* == term count with columns (filters excluded)            */
    const VfEntity* entities; /* [count]                                                  */
    void* const* columns;     /* [column_count] -> arrays of [count] components or NULL   */
    VfTick tick;
    float dt;     /* fixed tick duration in seconds                           */
    uint32_t lod; /* simulation LOD of this batch (0 = full)                  */
} VfIter;

typedef VfResult (*VfSystemFn)(VfSystemCtx* ctx, const VfIter* it, void* user);

#define VF_SYSTEM_FLAG_MAIN_THREAD 0x1u /* must run on main thread (rare; e.g. UI bindings)    */
#define VF_SYSTEM_FLAG_EXCLUSIVE   0x2u /* runs alone (structural/world-wide work)             */
#define VF_SYSTEM_FLAG_VOXEL_READ  0x4u
#define VF_SYSTEM_FLAG_VOXEL_EDIT  0x8u

typedef struct VfSystemDesc {
    uint32_t struct_size;
    VfStr name; /* "mygame:hunger"                                          */
    VfPhaseId phase;
    const VfTermDesc* terms;
    uint32_t term_count;
    const VfResourceAccess* resources;
    uint32_t resource_count;
    uint32_t every_n_ticks; /* 0/1 = every tick; N = 1/N of entities each tick (spread) */
    uint32_t flags;         /* VF_SYSTEM_FLAG_*                                         */
    const VfStr* run_after; /* explicit ordering by system name                         */
    uint32_t run_after_count;
    const VfStr* run_before;
    uint32_t run_before_count;
    VfStr mode;     /* run only while this mode is active; empty = always      */
    uint32_t grain; /* rows per parallel task; 0 = engine decides               */
    VfSystemFn fn;
    void* user; /* re-supplied on every registration (hot reload safe)      */
} VfSystemDesc;

/* Standard phases (games may register more between them). */
#define VF_PHASE_BEGIN_TICK   1u
#define VF_PHASE_PRE_TICK     2u
#define VF_PHASE_TICK         3u
#define VF_PHASE_POST_TICK    4u
#define VF_PHASE_WORLD_UPDATE 5u
#define VF_PHASE_END_TICK     6u

/* ===================================================================================== */
/* Commands & queries (single entry point for input, UI, AI, network, scenarios)          */
/* ===================================================================================== */

#define VF_CMD_KIND_COMMAND 1u /* mutates the world, journaled, applied at BeginTick         */
#define VF_CMD_KIND_QUERY   2u /* read-only, executed immediately on a snapshot              */

#define VF_CMD_FLAG_AI_EXPOSED     0x01u /* exported as an MCP tool                           */
#define VF_CMD_FLAG_DEV_ONLY       0x02u
#define VF_CMD_FLAG_CHEAT          0x04u
#define VF_CMD_FLAG_UNDOABLE       0x08u
#define VF_CMD_FLAG_REQUIRES_PAUSE 0x10u
#define VF_CMD_FLAG_LONG_RUNNING   0x20u

#define VF_COST_CHEAP     1u
#define VF_COST_MEDIUM    2u
#define VF_COST_EXPENSIVE 3u

/* validate: pure check, no side effects. apply: performs the change (commands) or writes the
 * result JSON (queries). args points to an instance of args_type.                            */
typedef VfResult (*VfCmdValidateFn)(VfCmdCtx* ctx, const void* args, void* user);
typedef VfResult (*VfCmdApplyFn)(VfCmdCtx* ctx, const void* args, VfJsonWriter* out, void* user);

typedef struct VfCommandDesc {
    uint32_t struct_size;
    VfStr name;                  /* "mygame.designate_mine"                                  */
    uint32_t kind;               /* VF_CMD_KIND_*                                            */
    uint32_t flags;              /* VF_CMD_FLAG_*                                            */
    uint32_t cost_hint;          /* VF_COST_*                                                */
    VfStr doc;                   /* becomes the MCP tool description                         */
    VfStr example_json;          /* optional example args                                    */
    const VfTypeDesc* args_type; /* schema of args (JSON Schema is generated from it)        */
    VfStr result_schema_json;    /* optional JSON Schema of the result                       */
    VfCmdValidateFn validate;    /* may be NULL                                              */
    VfCmdApplyFn apply;
    void* user;
} VfCommandDesc;

/* ===================================================================================== */
/* Voxels                                                                                */
/* ===================================================================================== */

#define VF_CHUNK_SIZE 32

#define VF_CHANNEL_STORAGE_PALETTED 1u
#define VF_CHANNEL_STORAGE_DENSE    2u
#define VF_CHANNEL_STORAGE_SPARSE   3u
#define VF_CHANNEL_STORAGE_BITSET   4u

#define VF_CHANNEL_AUTHORITATIVE 1u /* saved                                                  */
#define VF_CHANNEL_DERIVED       2u /* cache, rebuildable, not saved                          */
#define VF_CHANNEL_BLOCKS        0u /* id of core:blocks, the channel of voxel states */

typedef struct VfChannelDesc {
    uint32_t struct_size;
    VfStr name;            /* "mygame:designation"                                     */
    uint32_t element_bits; /* 1, 2, 4, 8, 16 or 32                                     */
    uint32_t storage;      /* VF_CHANNEL_STORAGE_*                                     */
    uint32_t persistence;  /* VF_CHANNEL_AUTHORITATIVE / DERIVED                       */
    uint32_t default_value;
    uint32_t flags;
    VfStr doc;
} VfChannelDesc;

typedef struct VfVoxelEdit {
    VfIVec3 pos;
    VfChannelId channel;
    uint32_t value; /* VfVoxelState for the blocks channel                      */
} VfVoxelEdit;

/* Batched change notification delivered to subscribers (FRAME_LIFETIME). */
typedef struct VfVoxelChange {
    VfIVec3 pos;
    VfChannelId channel;
    uint32_t old_value;
    uint32_t new_value;
} VfVoxelChange;

typedef VfResult (*VfVoxelChangeFn)(VfSystemCtx* ctx, const VfVoxelChange* changes, uint32_t count,
                                    void* user);

typedef struct VfVoxelSubscriptionDesc {
    uint32_t struct_size;
    VfStr name;
    const VfChannelId* channels; /* filter by channel; count 0 = all                         */
    uint32_t channel_count;
    VfPhaseId phase; /* where the callback runs (default POST_TICK)              */
    VfVoxelChangeFn fn;
    void* user;
} VfVoxelSubscriptionDesc;

/* ===================================================================================== */
/* Jobs                                                                                  */
/* ===================================================================================== */

#define VF_PRIORITY_CRITICAL 0u
#define VF_PRIORITY_HIGH     1u
#define VF_PRIORITY_NORMAL   2u
#define VF_PRIORITY_LOW      3u
#define VF_PRIORITY_IDLE     4u

typedef void (*VfJobFn)(void* user);
typedef void (*VfParallelForFn)(uint32_t begin, uint32_t end, void* user);

/* ===================================================================================== */
/* Engine-defined resources                                                              */
/* ===================================================================================== */

/* Simulation time, updated by the engine every tick. Read it with resource_find + resource_get. */
#define VF_RESOURCE_SIM_TIME "core:time"
typedef struct VfSimTime {
    VfTick tick;        /* last completed tick                                      */
    float dt;           /* fixed tick duration, seconds                             */
    float speed;        /* simulation speed multiplier                              */
    uint32_t paused;    /* 0/1                                                      */
    uint32_t tick_rate; /* ticks per second at speed 1                              */
} VfSimTime;

/* v0.16: the time of day (docs/architecture/03). The engine moves it; games read it like core:time and set it
 * with the command world.time.set. Part of the world: saved. */
#define VF_RESOURCE_DAY "core:day"
typedef struct VfDay {
    double hour;    /* 0..24                                                    */
    uint32_t day;   /* grows at midnight                                        */
    uint32_t on;    /* 0: the clock stands, the light does not depend on it     */
    float length;   /* seconds in a day                                         */
    float daylight; /* 0 at night .. 1 by day; 1 while off                      */
} VfDay;

/* v0.20: the weather (docs/architecture/06, "Погода"). The engine moves it; games read it like core:day and
 * set it with the command world.weather.set. Part of the world: saved. */
#define VF_RESOURCE_WEATHER "core:weather"
typedef struct VfWeather {
    double drift_x, drift_z; /* metres the clouds have gone                      */
    VfStringId now;          /* "pack:rain"; 0: none                             */
    uint32_t on;             /* 1: it changes by itself                          */
    float clouds;            /* 0..1, like the next ones                         */
    float rain;              /* snow where the biome has it, see voxels_weather  */
    float fog;
    float wet;            /* what lies under the open sky                     */
    float wind_x, wind_z; /* where it blows to, strength 0..1                 */
    float left;           /* seconds until the next one, with `on`            */
    uint32_t changes;
} VfWeather;
/* v0.25: the worlds of the player (docs/architecture/08, "Миры игрока"), for the screens of a menu. The
 * engine fills it from the folder of the saves; commands: saves.*. Not part of the world, so not for its
 * logic. */
#define VF_RESOURCE_SAVES "core:saves"
#define VF_SAVES_SHOWN    24u
typedef struct VfSaves {
    VfStringId id[VF_SAVES_SHOWN]; /* the last played first                          */
    VfStringId title[VF_SAVES_SHOWN];
    VfStringId note[VF_SAVES_SHOWN];    /* what the game wrote about it                   */
    VfStringId saved[VF_SAVES_SHOWN];   /* local time, "2026-12-26 16:40"                 */
    VfStringId picture[VF_SAVES_SHOWN]; /* for <img>; 0: none                             */
    uint32_t minutes[VF_SAVES_SHOWN];   /* of play                                        */
    uint32_t playable[VF_SAVES_SHOWN];  /* 0: the files are damaged                       */
    uint32_t backup[VF_SAVES_SHOWN];    /* 1: saves.restore can bring it back             */
    uint32_t count;                     /* rows in use                                    */
    VfStringId opened;                  /* id of the world that is played; 0: none        */
    VfStringId error;                   /* of the last saves.*, for the player; 0: none   */
    uint32_t changes;
} VfSaves;
#define VF_FALLS_NONE 0u
#define VF_FALLS_RAIN 1u
#define VF_FALLS_SNOW 2u
/* What comes down on a voxel. */
typedef struct VfWeatherAt {
    float amount;   /* 0..1; 0 under a roof                                      */
    uint32_t falls; /* VF_FALLS_* of the biome, also in dry weather              */
} VfWeatherAt;
/* Lightning has struck: near a source of interest, on the highest block there. */
#define VF_EVENT_LIGHTNING "core:lightning"
typedef struct VfLightning {
    VfDVec3 pos; /* on top of that block                                         */
    float power; /* 0..1                                                         */
    uint32_t pad;
} VfLightning;

/* ===================================================================================== */
/* Engine-defined components of entities in the world (v0.7)                             */
/* docs/architecture/03-ecs-and-simulation.md, "Сущности в мире". Names "core:*" belong  */
/* to the engine: games use these components but cannot register such names.             */
/* ===================================================================================== */

/* Where an entity stands. The picture moves smoothly between the ticks. */
#define VF_COMPONENT_TRANSFORM "core:transform"
typedef struct VfTransform {
    VfDVec3 pos; /* metres (1 voxel = 1 m); the origin of the model: feet, in the middle */
    VfVec3 rot;  /* degrees about X, then Y, then Z; y = 0 looks to +Z, 90 to +X         */
    float scale; /* default 1                                                            */
} VfTransform;

/* Moves the transform every tick (POST_TICK): through everything, or, with a core:body, along what it
 * meets. */
#define VF_COMPONENT_VELOCITY "core:velocity"
typedef struct VfVelocity {
    VfVec3 linear; /* metres per second, world axes                                      */
    float turn;    /* degrees per second about Y                                         */
} VfVelocity;

/* The voxel model that is drawn: "pack:name" of <pack>/entities/<name>.vfmodel.toml. */
#define VF_COMPONENT_MODEL "core:model"
typedef struct VfModelRef {
    VfStringId model;
} VfModelRef;

/* Which parts and colours of its model the entity shows (v0.10, ADR-061). Without it: the model as in the
 * file. With it a part that has an `option` is shown only if `show` names that option; parts without one
 * are always there. A colour of the palette is named by its slot, "hair"; "hair.1", "hair.2" are its
 * shades and keep their distance to it. Names the model does not have are skipped. */
#define VF_COMPONENT_VARIANT "core:variant"
#define VF_VARIANT_SHOW      24u
#define VF_VARIANT_TINTS     12u
typedef struct VfVariant {
    VfStringId show[VF_VARIANT_SHOW];  /* options, "hair/braids"; empty ones are skipped     */
    VfStringId slot[VF_VARIANT_TINTS]; /* colours to replace; empty ones are skipped         */
    uint32_t rgb[VF_VARIANT_TINTS];    /* 0xRRGGBB, by the index of slot                     */
} VfVariant;

/* Plays clips of the model. The game writes the first four fields, the engine the others. */
#define VF_COMPONENT_ANIM "core:anim"
typedef struct VfAnim {
    VfStringId clip;    /* wanted clip; empty: the model at rest                          */
    float speed;        /* default 1                                                      */
    float fade;         /* seconds from the old clip to the new one; default 0.2          */
    uint32_t restart;   /* 1: start the clip again; the engine sets it back to 0          */
    VfStringId playing; /* engine: the clip that plays                                    */
    float time;         /* engine: seconds since its start (loops wrap around)            */
    VfStringId from;    /* engine: the clip that fades out                                */
    float from_time;
    float blend;       /* engine: 0..1, share of `playing`                              */
    uint32_t finished; /* engine: 1 when a clip that plays once has ended                 */
} VfAnim;

/* Held by another entity: an item in a hand. Drawn at the end (tail) of the bone and moves with it;
 * the transform of the item, if it has one, follows the holder. */
#define VF_COMPONENT_ATTACH "core:attach"
typedef struct VfAttach {
    VfEntity to;
    VfStringId bone; /* empty: the origin of the holder                                   */
    VfVec3 offset;   /* metres, axes of the bone                                          */
    VfVec3 rot;      /* degrees                                                           */
    float scale;     /* default 1                                                         */
} VfAttach;

/* The entity is part of the world: it has a number for life, sleeps while its chunk is not loaded
 * and wakes with it. Entities without it are gone when their chunk is unloaded. */
#define VF_COMPONENT_PERSISTENT "core:persistent"
typedef struct VfPersistent {
    uint64_t number; /* 0: the engine gives one at the start of the next tick             */
} VfPersistent;

/* Tag: never sleeps and never goes with its chunk (the hero). */
#define VF_COMPONENT_AWAKE "core:awake"

/* An upright box that collides with voxels: gravity, sliding along walls, steps, ladders. Moves the
 * transform by core:velocity and stops the velocity at what it hits. Bodies pass through each other. */
#define VF_COMPONENT_BODY "core:body"
#define VF_BODY_GROUND    0x01u /* stands on something                                      */
#define VF_BODY_WALL      0x02u /* something stopped it sideways in this tick               */
#define VF_BODY_CEILING   0x04u
#define VF_BODY_CLIMB     0x08u /* at a climbable block: no gravity, sinks at most at climb */
#define VF_BODY_FLUID     0x10u
#define VF_BODY_WAITING   0x20u  /* its chunk is not loaded: it does not move                */
#define VF_BODY_CAREFUL   0x100u /* set by the game, kept: does not walk off an edge higher than step */
typedef struct VfBody {
    float width;    /* metres; default 0.6                                                */
    float height;   /* default 1.8                                                        */
    float step;     /* height it walks up without a jump; default 0.6                     */
    float gravity;  /* metres per second squared; default 24                              */
    float climb;    /* fastest way down at a ladder, m/s; 0: does not climb; default 3    */
    uint32_t flags; /* engine: VF_BODY_*, except VF_BODY_CAREFUL                          */
    float landed;   /* engine: speed it hit the ground with in this tick, 0 otherwise     */
} VfBody;

/* Where somebody looks: for view.follow and physics.raycast. The game turns it. */
#define VF_COMPONENT_LOOK "core:look"
typedef struct VfLook {
    float yaw;   /* degrees like VfTransform::rot.y: 0 looks to +Z, 90 to +X              */
    float pitch; /* degrees, up is positive                                               */
    float eye;   /* metres above the feet; default 1.6                                    */
} VfLook;

/* Hands of the first person: the model is drawn only while the camera looks out of the eyes of `of`
 * (view.world follow), and then instead of it. The origin of the model is the eye, +Z looks ahead. */
#define VF_COMPONENT_VIEW_MODEL "core:view_model"
typedef struct VfViewModel {
    VfEntity of;
} VfViewModel;

/* v0.12: a block marked for the player whom the camera follows (view.world follow): a frame around it, and
 * cracks. Drawn on the surface of the block, whatever its shape; the simulation does not read it. */
#define VF_COMPONENT_MARK "core:mark"
typedef struct VfMark {
    VfIVec3 voxel;
    uint32_t on;  /* 0: nothing is marked                                                 */
    float cracks; /* 0: none, 1: about to break                                           */
} VfMark;

/* v0.12: what kind of block a state is (voxels_info). */
#define VF_VOXEL_SOLID 0x01u
#define VF_VOXEL_FLUID 0x02u
#define VF_VOXEL_USE   0x04u /* v0.13: world.use switches it: a door */
typedef struct VfVoxelInfo {
    VfStringId kind; /* "mygame:stone"; empty for an unknown state                        */
    float hardness;
    uint32_t flags; /* VF_VOXEL_*                                                         */
} VfVoxelInfo;

/* v0.16: light at a voxel (voxels_light), 0..15 each. */
typedef struct VfLight {
    uint8_t sky;
    uint8_t r, g, b; /* of lamps                                                          */
} VfLight;

/* v0.19: a voxel of a blueprint that leaves the world as it is (blueprint_read). */
#define VF_BLUEPRINT_KEEP 0xFFFFFFFFu
/* v0.19: a named place in a building of the terrain (site_markers). */
typedef struct VfSiteMarker {
    VfStringId name;
    VfStringId site; /* kind of site in the recipe: "tower"                               */
    VfIVec3 pos;
    uint32_t facing; /* 0..5: north (-Z), east (+X), south, west, up, down                */
} VfSiteMarker;

/* An animation reached one of the events of its clip ("step", "hit"). */
#define VF_EVENT_CLIP "core:clip_event"
typedef struct VfClipEvent {
    VfEntity who;
    VfStringId name;
    VfStringId clip;
} VfClipEvent;

/* --- v0.14: sounds (docs/architecture/12-audio.md) ---
 * Send this event and the engine plays <pack>/sounds/ "pack:name". Nothing of the simulation depends on it.
 */
#define VF_EVENT_SOUND "core:sound"
typedef struct VfSound {
    VfDVec3 pos;      /* metres; with `at`: from the origin of that entity                 */
    VfEntity at;      /* 0, or the entity the sound goes along with                        */
    VfStringId sound; /* "pack:name", not a loop                                           */
    float volume;     /* 1: as in its file                                                 */
    float pitch;      /* 1: as in its file, 2: twice as fast                               */
    uint32_t pad;
} VfSound;

/* A loop that plays while the entity has it: a fire, the wind, music (a sound with range 0 needs no
 * core:transform). Another `sound` fades in while the old one fades out. */
#define VF_COMPONENT_EMITTER "core:emitter"
typedef struct VfEmitter {
    VfStringId sound;
    float volume; /* 0: silent */
    float pitch;
} VfEmitter;

/* The engine finds a way to `goal` over the blocks and moves the entity along it: writes the sideways part
 * of its core:velocity, jumps, climbs ladders. Needs core:body. The game writes the upper part, any time. */
#define VF_COMPONENT_WALK "core:walk"
#define VF_WALK_IDLE      0u
#define VF_WALK_SEARCHING 1u
#define VF_WALK_WALKING   2u
#define VF_WALK_ARRIVED   3u
#define VF_WALK_NO_WAY    4u /* stands where the goal is closest; tries again by itself     */
typedef struct VfWalk {
    VfDVec3 goal;   /* metres: feet                                                          */
    float speed;    /* metres per second; default 3                                          */
    float near;     /* arrived so close to the goal; default 0.5                             */
    float jump;     /* jumps up so high, up to 1.25; 0: does not jump; default 1.1           */
    float drop;     /* goes down an edge so high; default 3                                  */
    float turn;     /* degrees per second towards its way; 0: the game turns it; default 540 */
    uint32_t on;    /* 0: stands still                                                       */
    uint32_t state; /* engine: VF_WALK_*                                                   */
    uint32_t pad;
} VfWalk;

/* --- v0.15: particles (docs/architecture/05-rendering.md) ---
 * Send this event and <pack>/particles/ "pack:name" flies. Nothing of the simulation depends on it.
 */
#define VF_EVENT_BURST "core:burst"
typedef struct VfBurst {
    VfDVec3 pos;          /* metres; with `at`: from the origin of that entity             */
    VfEntity at;          /* 0, or the entity it begins at; it does not go along           */
    VfVec3 dir;           /* where to, any length; 0: up                                   */
    VfStringId particles; /* "pack:name"                                                   */
    VfVoxelState state;   /* the block whose pieces fly (particles with `block`)           */
    float amount;         /* times the count of the pack, up to 10                         */
} VfBurst;

/* --- v0.17: chunks that come and go (docs/architecture/03-ecs-and-simulation.md) --- */
#define VF_EVENT_CHUNK_LOADED   "core:chunk_loaded"
#define VF_EVENT_CHUNK_UNLOADED "core:chunk_unloaded"
typedef struct VfChunkEvent {
    VfIVec3 chunk;  /* times 32: its first voxel                                            */
    uint32_t fresh; /* 1: just as the generator makes it                                    */
    uint64_t slept; /* loaded: ticks it was not, to about a second; 0: unknown              */
} VfChunkEvent;

/* An entity is back with its chunk: make up for what it slept through. */
#define VF_EVENT_WOKE "core:woke"
typedef struct VfWoke {
    VfEntity who;
    uint64_t slept; /* ticks; 0: unknown                                                    */
} VfWoke;

/* --- v0.18: creatures (docs/architecture/06-world-systems.md) ---
 * <pack>/creatures/ "pack:name" says what they notice and do; the engine writes all of this. */
#define VF_COMPONENT_MIND "core:mind"
#define VF_MIND_SEES      2u
#define VF_MIND_HEARS     4u
#define VF_MIND_CLOSE     8u   /* chase: sees the target, as near as the rule wants              */
#define VF_MIND_OFF       256u /* set by the game: it moves the creature itself                  */
typedef struct VfMind {
    VfEntity target; /* whom it is about                                                    */
    VfDVec3 known;   /* where it noticed the target last                                    */
    VfDVec3 home;    /* wanders around it                                                   */
    uint64_t dice;
    VfStringId kind;
    VfStringId doing; /* the rule it follows: its name, or what it does                     */
    float since;      /* seconds since it noticed the target; below 0: never                */
    float scared;     /* seconds it still is                                                */
    float time;       /* seconds it does this                                               */
    float wait;
    uint32_t think;
    uint32_t flags; /* VF_MIND_*                                                            */
} VfMind;

/* Creatures can notice this entity. */
#define VF_COMPONENT_SIDE "core:side"
typedef struct VfSide {
    VfStringId side; /* the name that rules use                                             */
    float visible;   /* times the distance it is seen from; default 1                       */
    float loud;      /* times the distance its steps are heard from; default 1              */
} VfSide;

/* Send this: whoever cares for the side of `who` hears it `loud` metres away. */
#define VF_EVENT_NOISE "core:noise"
typedef struct VfNoise {
    VfDVec3 pos;
    VfEntity who;
    float loud;
    uint32_t pad;
} VfNoise;

/* Send this to a creature that was hit: rules with scared = true hold for so long. */
#define VF_EVENT_SCARE "core:scare"
typedef struct VfScare {
    VfEntity who;
    VfEntity from; /* who did it, or 0                                                      */
    float seconds;
    uint32_t pad;
} VfScare;

#define VF_EVENT_SPAWNED "core:spawned"
typedef struct VfSpawned {
    VfEntity who;
    VfStringId kind;
    uint32_t natural; /* 1: by the rules of `spawn`; 0: called with creature.spawn (since 0.23)  */
} VfSpawned;

/* Particles that come out of the entity while it has this: smoke, sparks. Needs core:transform. */
#define VF_COMPONENT_PARTICLES "core:particles"
typedef struct VfParticles {
    VfStringId particles;
    float amount;       /* times the rate of the pack, up to 10; 0: none                 */
    VfVec3 offset;      /* metres from the entity                                        */
    VfVoxelState state; /* as in VfBurst                                                 */
} VfParticles;

/* v0.20: light that goes with the entity: a torch in a hand. For the picture only: voxels_light and the
 * creatures do not see it. Walls stop it. Of all, the eight nearest to the eye shine. Needs core:transform.
 */
#define VF_COMPONENT_LIGHT  "core:light"
#define VF_LIGHT_MAX_RADIUS 14.0f
typedef struct VfPointLight {
    VfVec3 color;  /* 0..1 each                                                          */
    float radius;  /* metres, up to 14; 0: off                                           */
    VfVec3 offset; /* metres from the entity                                             */
    float flicker; /* 0: steady, 1: like a fire in the wind                              */
} VfPointLight;

/* v0.22: a colour over the whole entity: the flash of a blow, frost, a ghost. For the picture only. The game
 * writes it anew as it fades. Parts of the model keep their light and shade. */
#define VF_COMPONENT_TINT "core:tint"
typedef struct VfTint {
    uint32_t rgb; /* 0xRRGGBB                                                           */
    float amount; /* 0: none, 1: nothing of its own colours is left                     */
} VfTint;

/* v0.24: the camera that follows this entity (view.world {follow}) trembles: a blow, a blast nearby. For the
 * picture only: core:look and what it aims at stay. The game writes it anew as it fades. */
#define VF_COMPONENT_SHAKE "core:shake"
typedef struct VfShake {
    float amount; /* 0: none, 1: as much as one can stand                              */
} VfShake;

/* v0.23: a second clip over that of core:anim: a blow while the legs run on. Only the channels that the clip
 * has keys for are taken from it, the others stay as core:anim has them. An empty clip fades the layer out.
 * The first ten fields are those of VfAnim. `turn` is added to the turn of `bone`, also without a clip: an
 * archer who aims up. */
#define VF_COMPONENT_ANIM_OVER "core:anim_over"
typedef struct VfAnimOver {
    VfStringId clip;
    float speed;
    float fade;
    uint32_t restart;
    VfStringId playing; /* engine, to `finished`                                          */
    float time;
    VfStringId from;
    float from_time;
    float blend;
    uint32_t finished;
    VfStringId bone; /* the one that `turn` turns                                        */
    VfVec3 turn;     /* degrees                                                          */
    VfVec3 turned;   /* engine: `turn` of the last two ticks, for a smooth picture       */
    VfVec3 turned_before;
} VfAnimOver;

/* entities_points: where a point of the model of an entity is now, as its clips and its holder put it: the
 * tip of a sword in a hand. */
typedef struct VfPointQuery {
    VfEntity entity;
    VfStringId bone; /* moves with this bone and counts from its end; empty: from the origin of the model */
    VfVec3 offset;   /* metres, axes of the model at rest                                 */
} VfPointQuery;

/* entities_near: the entities with a transform within `radius` of `center`. */
#define VF_NEAR_MAX_RADIUS 256.0f
typedef struct VfNearQuery {
    VfDVec3 center;
    float radius;
    uint32_t max; /* the nearest so many                                                  */
} VfNearQuery;
typedef struct VfNearHit {
    VfEntity entity;
    float distance;
    uint32_t pad;
} VfNearHit;

/* rays_cast: the first thing along a ray. Blocks by their real shape (over a slab, past an open door),
 * entities by the box of their core:body. */
#define VF_RAY_BLOCKS       0x1u
#define VF_RAY_ENTITIES     0x2u
#define VF_RAY_MAX_DISTANCE 256.0f
#define VF_RAY_HIT_NONE     0u
#define VF_RAY_HIT_BLOCK    1u
#define VF_RAY_HIT_ENTITY   2u
typedef struct VfRayQuery {
    VfDVec3 origin;
    VfVec3 dir;      /* any length but zero                                               */
    float max;       /* metres, up to 256                                                 */
    VfEntity ignore; /* whose eye it is                                                   */
    uint32_t flags;  /* VF_RAY_*                                                          */
    uint32_t pad;
} VfRayQuery;
typedef struct VfRayHit {
    VfEntity entity;
    VfIVec3 voxel;
    uint32_t state; /* of the voxel                                                       */
    uint32_t kind;  /* VF_RAY_HIT_*                                                       */
    uint32_t face;  /* +X -X +Y -Y +Z -Z; 6: the ray starts inside                        */
    float distance;
    uint32_t pad;
} VfRayHit;

/* ===================================================================================== */
/* Input and modes (docs/architecture/10)                                                 */
/* ===================================================================================== */

/* What the player does, not which key it is: "mygame:jump". People change the keys, commands and
 * scenarios feed the same actions (input.action). */
#define VF_ACTION_BUTTON 0u
#define VF_ACTION_MOTION 1u /* two axes summed over a tick: the mouse                      */
typedef struct VfActionDesc {
    uint32_t struct_size;
    VfStr name;
    uint32_t kind;     /* VF_ACTION_*                                                     */
    const VfStr* keys; /* defaults: "W", "Space", "Shift", "MouseLeft", "WheelUp", "MouseMove" */
    uint32_t key_count;
    const VfStr* modes; /* heard only while one of them is on top of the stack; none: always */
    uint32_t mode_count;
    VfStr command; /* run when it is pressed, also while the game stands still; may be empty */
    VfStr command_args_json;
    VfStr doc;
} VfActionDesc;

#define VF_ACTION_DOWN     0x1u
#define VF_ACTION_PRESSED  0x2u /* went down since the last tick, even if it is up again    */
#define VF_ACTION_RELEASED 0x4u
typedef struct VfActionState {
    VfStr name;
    float x, y; /* motion since the last tick: pixels, right and down                     */
    uint32_t flags;
    uint32_t pad;
} VfActionState;

/* A mode of the game: playing, an open inventory, a pause. Modes lie in a stack; the top one hears the
 * actions. Systems of a mode (VfSystemDesc::mode) run while it is anywhere in the stack. */
#define VF_MODE_CAPTURE_MOUSE 0x1u /* hides the cursor and keeps it while on top            */
#define VF_MODE_PAUSE         0x2u /* the simulation stands still while it is in the stack  */
typedef struct VfModeDesc {
    uint32_t struct_size;
    VfStr name;
    uint32_t flags; /* VF_MODE_*                                                          */
    VfStr doc;
} VfModeDesc;

/* ===================================================================================== */
/* Logging                                                                               */
/* ===================================================================================== */

#define VF_LOG_TRACE 0u
#define VF_LOG_DEBUG 1u
#define VF_LOG_INFO  2u
#define VF_LOG_WARN  3u
#define VF_LOG_ERROR 4u

/* ===================================================================================== */
/* Engine API table (engine -> game). Append-only.                                       */
/* ===================================================================================== */

typedef struct VfEngineApi {
    uint32_t struct_size;
    uint32_t abi_major;
    uint32_t abi_minor;

    /* --- diagnostics --- */
    VfStr (*last_error)(VfEngine* e); /* message for the last failed call on this thread    */
    void (*log)(VfEngine* e, uint32_t level, VfStr module, VfStr file, uint32_t line, VfStr msg);
    uint64_t (*profile_begin)(VfEngine* e, VfStr zone_name, VfStr file, uint32_t line);
    void (*profile_end)(VfEngine* e, uint64_t zone);
    void (*profile_plot)(VfEngine* e, VfStr name, double value);

    /* --- memory (Rust #[global_allocator] and frame arena) --- */
    void* (*mem_alloc)(size_t size, size_t align, uint32_t tag);
    void (*mem_free)(void* ptr, size_t size, size_t align, uint32_t tag);
    void* (*frame_alloc)(VfSystemCtx* ctx, size_t size, size_t align); /* freed at tick end   */

    /* --- strings --- */
    VfStringId (*string_intern)(VfEngine* e, VfStr s);
    VfStr (*string_get)(VfEngine* e, VfStringId id);

    /* --- registration (init / reload only) --- */
    VfResult (*component_register)(VfEngine* e, const VfTypeDesc* desc, VfComponentId* out_id);
    VfResult (*resource_register)(VfEngine* e, const VfTypeDesc* desc, const void* initial,
                                  VfResourceId* out_id);
    VfResult (*phase_register)(VfEngine* e, VfStr name, VfPhaseId after, VfPhaseId* out_id);
    VfResult (*system_register)(VfEngine* e, const VfSystemDesc* desc, VfSystemId* out_id);
    VfResult (*command_register)(VfEngine* e, const VfCommandDesc* desc);
    VfResult (*channel_register)(VfEngine* e, const VfChannelDesc* desc, VfChannelId* out_id);
    VfResult (*voxel_subscribe)(VfEngine* e, const VfVoxelSubscriptionDesc* desc);
    VfResult (*content_schema_register)(VfEngine* e, VfStr kind, const VfTypeDesc* desc);

    /* --- ids / registries --- */
    VfResult (*voxel_state_lookup)(VfEngine* e, VfStr name, VfVoxelState* out); /* "core:granite[axis=y]" */
    VfResult (*registry_lookup)(VfEngine* e, VfStr registry, VfStr name, uint32_t* out_id);

    /* --- inside systems: world access --- */
    VfWorld* (*ctx_world)(VfSystemCtx* ctx);
    uint64_t (*ctx_rng_u64)(VfSystemCtx* ctx, uint32_t stream); /* deterministic per stream  */
    VfResult (*resource_get)(VfSystemCtx* ctx, VfResourceId id, void** out_ptr); /* access as declared */

    /* --- structural changes ---
     * In systems they are buffered and applied at the sync point after the phase. Ids returned by
     * entities_spawn are then PROVISIONAL: valid in later calls of the same phase and inside
     * VF_FIELD_ENTITY fields of data passed to these calls; the engine swaps in the real ids at the
     * sync point. In commands (between ticks) changes apply immediately and ids are final.
     * set/remove on a dead entity fail with VF_ERR_INVALID_HANDLE; destroy ignores dead entities;
     * get reports dead or provisional entities as absent (out_present = 0). Since v0.4 a system may
     * get only components it declared (a column term or VF_ACCESS_LOOKUP), otherwise
     * VF_ERR_WRONG_PHASE: undeclared reads would race with parallel writers. */
    VfResult (*entities_spawn)(VfSystemCtx* ctx, const VfComponentId* comps, uint32_t comp_count,
                               const void* const* comp_data, /* [comp_count] arrays of [n]; NULL entry
                                                                (or whole array) = defaults */
                               uint32_t n, VfEntity* out_entities /* [n] */);
    VfResult (*entities_destroy)(VfSystemCtx* ctx, const VfEntity* entities, uint32_t n);
    VfResult (*components_set)(VfSystemCtx* ctx, VfComponentId comp, const VfEntity* entities,
                               const void* data, uint32_t n);
    VfResult (*components_remove)(VfSystemCtx* ctx, VfComponentId comp, const VfEntity* entities, uint32_t n);
    VfResult (*components_get)(VfSystemCtx* ctx, VfComponentId comp, const VfEntity* entities, void* out_data,
                               uint8_t* out_present, uint32_t n); /* random access, batched */

    /* --- voxels (docs/architecture/04-voxel-world.md) ---
     * A system declares access with VF_SYSTEM_FLAG_VOXEL_READ / _EDIT (edit implies read), otherwise
     * VF_ERR_WRONG_PHASE; commands have full access. Reads see the world as of the last sync point.
     * Voxels that are not loaded read as the channel default and the call returns
     * VF_ERR_NOT_LOADED (the output is still filled). In systems edits are buffered and applied at the
     * sync point after the phase, in task order: the last edit of a voxel wins, edits of voxels that
     * are not loaded are dropped and counted. In commands edits apply at once.
     * voxels_raycast finds the first voxel that is neither air nor fluid, max_dist 0..4096;
     * out_hit_face: 0..5 = +X -X +Y -Y +Z -Z (the face the ray enters), 6 = starts inside.
     * voxel_subscribe: the callback runs in its phase as an exclusive system, with the changes since
     * the previous run in batches of up to 4096; several edits of one voxel give one change.
     * registry_lookup knows the registries "channels" and "voxel_states".                      */
    VfResult (*voxels_read_box)(VfSystemCtx* ctx, VfIBox box, VfChannelId channel, uint32_t* out,
                                size_t out_count); /* layout: x fastest, then z, then y       */
    VfResult (*voxels_read_points)(VfSystemCtx* ctx, VfChannelId channel, const VfIVec3* pos, uint32_t* out,
                                   uint32_t n);
    VfResult (*voxels_edit)(VfSystemCtx* ctx, const VfVoxelEdit* edits, uint32_t n); /* buffered */
    VfResult (*voxels_fill_box)(VfSystemCtx* ctx, VfIBox box, VfChannelId channel, uint32_t value);
    VfResult (*voxels_raycast)(VfSystemCtx* ctx, const VfDVec3* origins, const VfVec3* dirs,
                               const float* max_dist, uint32_t n, VfIVec3* out_hit_pos, uint8_t* out_hit_face,
                               uint8_t* out_hit /* bool */);

    /* --- commands (from game code, e.g. UI) --- */
    VfResult (*command_submit)(VfEngine* e, VfStr name, const void* args); /* next tick         */
    VfResult (*command_submit_json)(VfEngine* e, VfStr name, VfStr args_json);
    VfWorld* (*cmd_ctx_world)(VfCmdCtx* ctx);
    VfSystemCtx* (*cmd_ctx_as_system)(VfCmdCtx* ctx); /* reuse voxel/entity calls in apply  */

    /* --- JSON writer (query results) --- */
    void (*json_begin_object)(VfJsonWriter* w);
    void (*json_end_object)(VfJsonWriter* w);
    void (*json_begin_array)(VfJsonWriter* w);
    void (*json_end_array)(VfJsonWriter* w);
    void (*json_key)(VfJsonWriter* w, VfStr key);
    void (*json_string)(VfJsonWriter* w, VfStr v);
    void (*json_i64)(VfJsonWriter* w, int64_t v);
    void (*json_f64)(VfJsonWriter* w, double v);
    void (*json_bool)(VfJsonWriter* w, bool v);
    void (*json_null)(VfJsonWriter* w);
    VfResult (*json_component)(VfJsonWriter* w, VfComponentId comp, const void* data); /* via schema */

    /* --- jobs (games must not create their own threads) --- */
    /* Background job; returns 0 if it already ran inline (no workers or queue full). The engine
     * waits for all jobs before unloading the game module. */
    VfJobHandle (*job_spawn)(VfEngine* e, uint32_t priority, VfJobFn fn, void* user);
    void (*job_wait)(VfEngine* e, VfJobHandle h); /* allowed only outside systems             */
    /* Fork-join over [0, count) in chunks of `grain`; returns when all chunks ran. fn runs on any
     * thread and must not use ctx (it is not thread-safe); it writes only its own range. */
    void (*parallel_for)(VfSystemCtx* ctx, uint32_t count, uint32_t grain, VfParallelForFn fn, void* user);

    /* --- modes --- */
    /* Never implemented; mode_define took its place. */
    VfResult (*mode_register)(VfEngine* e, VfStr name, VfStr camera, VfStr input_context,
                              VfStr render_preset);

    /* Append new functions BELOW this line only. Bump VF_ABI_MINOR. */

    /* --- v0.2 --- */
    /* Finds a resource by name; fails with VF_ERR_SCHEMA_MISMATCH if its size != expected_size. */
    VfResult (*resource_find)(VfEngine* e, VfStr name, uint32_t expected_size, VfResourceId* out_id);
    /* Sets this thread's last_error message (games use it to explain a failing VfResult). */
    void (*error_set)(VfEngine* e, VfStr message);

    /* --- v0.3 --- */
    /* Finds a component type by name; fails with VF_ERR_SCHEMA_MISMATCH if its size != expected_size. */
    VfResult (*component_find)(VfEngine* e, VfStr name, uint32_t expected_size, VfComponentId* out_id);

    /* --- v0.5: events (docs/architecture/03-ecs-and-simulation.md, "События") ---
     * A typed channel of POD events. Systems send events into their task; the sync point after
     * the phase merges them in task order. A system reads the events merged after its previous
     * run, so it sees each event once: events of earlier phases of the same tick and of the
     * previous tick (events live two ticks). Commands send immediately and read everything
     * retained. `capacity` bounds events per tick (0 = 1024); extra events are dropped with a
     * warning. VF_FIELD_ENTITY fields may hold provisional ids of the same task: the merge swaps
     * in real ids. */
    VfResult (*event_register)(VfEngine* e, const VfTypeDesc* desc, uint32_t capacity, VfEventId* out_id);
    /* Fails with VF_ERR_SCHEMA_MISMATCH if the event's size != expected_size. */
    VfResult (*event_find)(VfEngine* e, VfStr name, uint32_t expected_size, VfEventId* out_id);
    VfResult (*events_send)(VfSystemCtx* ctx, VfEventId id, const void* data, uint32_t n);
    /* *out_data points to *out_count events, valid only during the current call. */
    VfResult (*events_read)(VfSystemCtx* ctx, VfEventId id, const void** out_data, uint32_t* out_count);

    /* --- v0.7: entities in the world ---
     * Searches around many points at once. Positions are those at the start of the tick (in commands:
     * the current ones). Hits of query i begin at out_hits[sum of max of the queries before it],
     * nearest first; out_counts[i] tells how many. `with` filters by components. */
    VfResult (*entities_near)(VfSystemCtx* ctx, const VfNearQuery* queries, uint32_t n,
                              const VfComponentId* with, uint32_t with_count, VfNearHit* out_hits,
                              uint32_t hit_capacity, uint32_t* out_counts);
    /* Live entities with these numbers (core:persistent); 0: unknown or asleep. As of tick start. */
    VfResult (*entities_by_number)(VfSystemCtx* ctx, const uint64_t* numbers, uint32_t n,
                                   VfEntity* out_entities);

    /* --- v0.8: bodies, input, modes --- */
    /* Systems need VF_SYSTEM_FLAG_VOXEL_READ. Entities stand where they were at the start of the tick. */
    VfResult (*rays_cast)(VfSystemCtx* ctx, const VfRayQuery* queries, uint32_t n, VfRayHit* out_hits);
    /* Inside init. Modes come before the actions and systems that name them. */
    VfResult (*mode_define)(VfEngine* e, const VfModeDesc* desc);
    VfResult (*action_register)(VfEngine* e, const VfActionDesc* desc);
    /* Every action as it is in this tick, valid until the call returns. */
    VfResult (*input_read)(VfSystemCtx* ctx, const VfActionState** out_actions, uint32_t* out_count);

    /* --- v0.11: tables of the game ---
     * content_schema_register (inside init) declares a kind: the engine reads <pack>/<kind>/ (toml files), a
     * table [name] per row, after init and on resource.reload. A string field with registry_name must name a
     * row of that kind, or of "voxel_types", "entity_models"; "name" alone means the same pack.
     * content_rows: all rows, sorted by name ("pack:name"), one after another. Valid until the call of
     * the system or command returns; rows never change during a tick. */
    VfResult (*content_rows)(VfEngine* e, VfStr kind, uint32_t expected_size, const void** out_rows,
                             const VfStringId** out_names, uint32_t* out_count);

    /* --- v0.12 --- what the states of voxels are; unknown ones give an empty type. */
    VfResult (*voxels_info)(VfEngine* e, const uint32_t* states, uint32_t n, VfVoxelInfo* out);

    /* --- v0.16 --- the light at voxels, as of the last sync point; access as for voxels_read_points. The sky
     * is that of the day: times VfDay::daylight for what comes at this hour. VF_ERR_NOT_LOADED: some points
     * are not loaded (dark), the others are filled. */
    VfResult (*voxels_light)(VfSystemCtx* ctx, const VfIVec3* pos, VfLight* out, uint32_t n);

    /* --- v0.19: buildings ---
     * blueprint_read: "pack:tower" or "own:house" after `turns` quarters clockwise. out_states: x fastest,
     * then z, then y, VF_BLUEPRINT_KEEP where the world stays; NULL: only the size. out_ground: the layer
     * that stands on the ground.
     * site_markers: the markers of the terrain's sites in a box (max exclusive, at most 4096 wide in x and
     * z); computed, so nothing has to be loaded and changes of players do not show. VF_ERR_BUFFER_TOO_SMALL:
     * out_count tells how many there are. */
    VfResult (*blueprint_read)(VfEngine* e, VfStr name, uint32_t turns, VfIVec3* out_size,
                               int32_t* out_ground, uint32_t* out_states, size_t out_len);
    VfResult (*site_markers)(VfEngine* e, VfIBox box, VfSiteMarker* out, uint32_t max, uint32_t* out_count);

    /* --- v0.20 --- the rain or snow on voxels; access and VF_ERR_NOT_LOADED as for voxels_light. */
    VfResult (*voxels_weather)(VfSystemCtx* ctx, const VfIVec3* pos, VfWeatherAt* out, uint32_t n);

    /* --- v0.21 --- the biome at voxels as the terrain names it ("forest"), empty: none. Computed from the
     * seed, so nothing has to be loaded. */
    VfResult (*voxels_biomes)(VfEngine* e, const VfIVec3* pos, VfStringId* out, uint32_t n);

    /* --- v0.23 --- points of models in the world, as they stand after the last tick. Systems must declare
     * core:transform, core:model, core:anim, core:anim_over and core:attach. out_found[i] = 0: no such
     * entity, model or bone. */
    VfResult (*entities_points)(VfSystemCtx* ctx, const VfPointQuery* queries, uint32_t n, VfDVec3* out,
                                uint8_t* out_found);
} VfEngineApi;

/* ===================================================================================== */
/* Game API table (game -> engine)                                                       */
/* ===================================================================================== */

typedef struct VfGameApi {
    uint32_t struct_size;
    uint32_t abi_major; /* must equal the engine's VF_ABI_MAJOR                     */
    uint32_t abi_minor; /* engine supports games with abi_minor <= its own          */
    VfStr name;         /* "mygame"                                                 */
    VfStr version;      /* game version string                                      */

    /* Register components, systems, commands, channels, modes. Called on start and after every
     * hot reload (is_reload = true). The game must not keep state across calls except through
     * engine-owned components/resources.                                                      */
    VfResult (*init)(VfEngine* e, const VfEngineApi* api, bool is_reload);

    /* Called at a tick boundary before the module is unloaded for hot reload. */
    VfResult (*before_reload)(VfEngine* e);

    void (*shutdown)(VfEngine* e);
} VfGameApi;

/* The single symbol a game module exports. Return NULL if abi_major is unsupported. */
typedef const VfGameApi* (*VfGameEntryFn)(uint32_t abi_major, uint32_t abi_minor);
#define VF_GAME_ENTRY_SYMBOL "vf_game_entry"

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* VF_API_H */
