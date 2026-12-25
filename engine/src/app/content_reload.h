#pragma once

#include "vf/vf_api.h"

#include "app/life.h"
#include "blocks/world_blocks.h"
#include "core/types.h"
#include "entity/models.h"
#include "world/light_probe.h"
#include "world/voxel_content.h"
#include "worldgen/terrain.h"

#include <atomic>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct VfEngine;

// Content packs while the engine runs: reading them anew, types that are gone, watching the files
// (docs/architecture/08-persistence-content.md, "Перезагрузка"; ADR-091).
namespace vf {

// Everything that comes from the packs alone, next to what is in use until it is complete.
struct VoxelContent {
    std::vector<world::ContentPack> packs; // in the order of their dependencies
    world::VoxelRegistry registry;
    std::vector<world::VoxelRegistry::Moved> moved;
    std::vector<worldgen::Terrain> terrains;
    worldgen::StructureSet structures;
    world::BlueprintSet blueprints;
    world::StateTurns turns;
    std::vector<const std::vector<worldgen::Structure>*> grown; // LifeRuntime::structures
    sim::Life life;
    blocks::WorldBlocks blocks;
    std::vector<world::LightTraits> light;
    entity::ModelLibrary models;
};

// Reads and orders the packs in these folders.
[[nodiscard]] bool read_packs(std::span<const std::string> dirs, std::vector<world::ContentPack>* out,
                              std::vector<std::string>* errors);
// Fills the rest from `out->packs`; `pool` may be null (in a job). `before` and `lost`: see load_voxel_types.
// `models`: also the models of entities and of every block.
[[nodiscard]] bool build_content(u32 tick_rate, jobs::Pool* pool, const world::VoxelRegistry* before,
                                 std::vector<world::VoxelType> lost, bool models, VoxelContent* out,
                                 std::vector<std::string>* errors);

// The files of the packs on the disk; looked at by a background job.
struct FileTimes {
    std::vector<std::string> folders; // with their files, no subfolders
    std::vector<std::pair<std::string, u64>> files;
    std::atomic<bool> done{false};
};

// The slow part of a reload, in a background job: the tick goes on meanwhile.
struct PreparedContent {
    std::vector<std::string> dirs;
    const world::VoxelRegistry* before = nullptr; // nobody replaces it while jobs run (jobs::Pool::wait_idle)
    u32 tick_rate = 0, epoch = 0;
    VoxelContent content;
    std::vector<std::string> errors;
    bool screens = true; // something changed that they show; they take the longest to open
    std::atomic<bool> done{false};
};

struct ContentRuntime {
    std::vector<world::ContentPack> packs; // as loaded, in order
    u32 epoch = 0;                         // of the looks of the world; grows with every change of the types
    u32 reloads = 0;                       // that succeeded
    std::vector<std::string> errors;       // of the last content.reload; empty: it succeeded
    bool watch = false;
    u64 job = 0;
    std::unique_ptr<FileTimes> looking;
    std::unique_ptr<PreparedContent> preparing; // by watch_content for the content.reload that follows
    std::vector<std::pair<std::string, u64>> known, changing;
    bool has_known = false;
    u64 next_look_ns = 0;
};

struct ContentReport {
    std::vector<std::string> added, lost, back; // voxel types
    u32 moved = 0;                              // states whose number had to change
    std::vector<std::string> resources;
    std::string ui_error; // the screens are the last step: the rest is in use all the same
};

// Reads every kind of content again: all or nothing. `check_only`: nothing changes, only the errors.
// Between ticks, main thread.
[[nodiscard]] bool reload_content(VfEngine& e, bool check_only, ContentReport* report,
                                  std::vector<std::string>* errors);
// Gives numbers to voxel states of a save that the content does not know, see world::lost_types.
[[nodiscard]] bool keep_lost_states(VfEngine& e, std::span<const std::string> states, std::string* error);
// The window and --watch-content: runs content.reload when files of the packs have changed and rest.
void watch_content(VfEngine& e);

} // namespace vf
