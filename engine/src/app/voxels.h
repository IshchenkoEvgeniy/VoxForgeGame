#pragma once

#include "vf/vf_api.h"

#include "app/life.h"
#include "app/world_state.h"
#include "blocks/world_blocks.h"
#include "core/types.h"
#include "sim/fluids.h"
#include "world/edits.h"
#include "world/light_probe.h"
#include "world/voxel_content.h"
#include "world/voxel_world.h"
#include "world/world_save.h"
#include "worldgen/streamer.h"

#include <span>
#include <string>
#include <vector>

struct VfEngine;

namespace vf {

// A save that runs in the background. The job owns nothing but this struct; the main thread reads
// it after the job is done.
struct SaveJob {
    u64 handle = 0;
    world::SaveRequest request;
    world::WorldSnapshot snapshot;
    entity::WorldState state;
    bool has_state = false; // false: tests without entities
    StateCounts counts;
    world::SaveResult result;
    std::string error;
    bool ok = false;
    u64 started_ns = 0; // reporting only
    u64 finished_ns = 0;
};

struct WorldSaveState {
    std::string dir; // the save this world belongs to; empty: never saved or loaded
    std::string name;
    u32 generation = 0; // its number: a mismatch on disk means that someone else wrote there
    std::unique_ptr<SaveJob> job;
    // The last finished save.
    bool has_last = false;
    std::string last_error; // empty: it succeeded
    world::SaveResult last;
    StateCounts last_counts;
    f64 last_ms = 0;
    // world.autosave: into `dir`, once the world has one.
    u64 autosave_ticks = 0; // between two saves; 0: no
    u64 autosave_due = 0;   // VfEngine::ticks_run
    u32 autosave_seconds = 0;
    bool autosave_on_exit = false;
};

// The voxel world of an engine and what connects it to the tick (docs/architecture/04, ADR-041).
struct VoxelRuntime {
    VoxelRuntime() = default;
    VoxelRuntime(const VoxelRuntime&) = delete; // `world` refers to `channels`
    VoxelRuntime& operator=(const VoxelRuntime&) = delete;

    world::VoxelRegistry registry;
    world::ChannelRegistry channels;
    world::VoxelWorld world{channels};
    // Per phase: changes that the subscribers of this phase have not seen yet. A log is emptied when
    // its phase has run, so it covers one tick (or one pause: it is bounded by the touched chunks).
    world::ChangeLog logs[VF_PHASE_END_TICK + 1];
    world::EditApplier applier;
    std::vector<world::LightTraits> light{
        {}};                    // by state, what it does to light; fixed after the content is loaded
    blocks::WorldBlocks blocks; // models and neighbour rules of the types
    world::ChangeLog rule_log;  // what the rules have not looked at yet; empty between calls
    world::EditBuffer rule_edits;
    sim::Fluids fluids;         // water that flows (docs/architecture/06, ADR-079)
    world::ChangeLog fluid_log; // like rule_log
    world::EditBuffer fluid_edits;
    LifeRuntime living; // blocks that grow, wither and burn (docs/architecture/06, ADR-088)
    u64 changed_total = 0;
    u64 not_loaded_total = 0;
    u64 next_warning_tick = 0;
    WorldSaveState save;
    std::vector<worldgen::Terrain> terrains; // by name; fixed after the content is loaded
    world::BlueprintSet blueprints;          // too
    world::BlueprintSet own_blueprints;      // "own:house": saved or opened while the engine runs
    world::StateTurns turns;
    const world::Blueprint* find_blueprint(std::string_view name) const; // of either
    worldgen::Streamer streamer;
    struct Follower { // a source of interest that goes with an entity
        std::string source;
        VfEntity entity;
    };
    std::vector<Follower> followers; // at most worldgen::kMaxSources
    const worldgen::Terrain* find_terrain(std::string_view name) const;
};

// Start of a tick, before the streamer: sources go where their entities are; those of dead ones end.
void move_followers(VfEngine& e);
// Metres aside and up around the entity that its source of interest surely loads; untouched without one.
void loaded_reach(const VfEngine& e, VfEntity followed, f32 reach[2]);

// Largest box of one read (values) and of one fill (voxels).
constexpr i64 kMaxVoxelRead = i64{1} << 24;
constexpr i64 kMaxVoxelFill = i64{1} << 33;

// Loads voxel types from pack folders (--content). Before the game: its init looks states up.
bool load_voxel_content(VfEngine& e, std::span<const std::string> packs);
// resources/*.toml of the packs into the resources of the loaded game; all or nothing.
[[nodiscard]] bool load_content_resources(VfEngine& e, std::string* error,
                                          std::vector<std::string>* names = nullptr);

// Applies edit buffers in order, then the neighbour rules around what changed (fences connect, half a
// door goes with the other); subscribers see both as one change. Only at sync points and in commands (main
// thread).
world::EditStats apply_voxel_edits(VfEngine& e, std::span<const world::EditBuffer* const> buffers);

// One tick of the fluids: before the phase WorldUpdate.
void run_fluids(VfEngine& e);

// [min, max) to an inclusive box; an error for coordinates out of range and too large boxes. An
// empty box is valid.
bool voxel_box(const VfIBox& in, i64 max_volume, IBox* out, std::string* error);
// A value that the channel can hold (for core:blocks: a known state).
bool check_voxel_value(const VoxelRuntime& v, world::ChannelId channel, u32 value, std::string* error);

// Replaces the voxel world by an empty one that `terrain` (nullptr: nothing) fills on demand.
void create_world(VfEngine& e, const worldgen::Terrain* terrain, u64 seed);
// Before it, for a new game: the entities and the progress of the old one go, the ticks begin at 0. Resources
// in `keep` stay.
void clear_world(VfEngine& e, u64 seed, std::span<const std::string_view> keep);
// Starts a save into `dir` (empty: where the world was saved or loaded last). Main thread, between
// ticks. In the background only the snapshot happens now; poll_world_save picks up the result.
// Otherwise returns when the save is complete.
VfResult start_world_save(VfEngine& e, std::string_view dir, bool overwrite, bool background,
                          std::string* error);
// Takes over the result of a finished background save. `wait`: blocks until it is finished.
void poll_world_save(VfEngine& e, bool wait);
void set_autosave(VfEngine& e, u32 seconds, bool on_exit);
void autosave_world(VfEngine& e); // end of a tick
void save_world_on_exit(VfEngine& e);
struct LoadReport {
    world::SaveManifest manifest;
    bool has_state = false; // false: a save of format 1, voxels only
    StateCounts counts;
    std::vector<std::string> missing;
    std::vector<std::string> lost; // voxel states that the content does not know: kept under their names
};
// Replaces the voxels, entities, resources, the tick and the seed by those of a save (format 1: the voxels
// alone). On failure the running world stays as it is.
VfResult load_world(VfEngine& e, std::string_view dir, bool allow_missing, LoadReport* report,
                    std::string* error);

} // namespace vf
