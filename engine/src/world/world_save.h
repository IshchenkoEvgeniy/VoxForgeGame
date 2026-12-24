#pragma once

#include "core/types.h"
#include "jobs/pool.h"
#include "world/region_file.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Saves of a voxel world (docs/architecture/08-persistence-content.md, ADR-042):
//   <dir>/world.toml                 name, seed, tick, generation and the list of region files
//   <dir>/regions/r.X.Y.Z.G.vfr      region (X, Y, Z) as written by save number G
//   <dir>/state.G.vfs                entities and resources (entity/state_file.h), whole every time
// Region files are never changed: a save writes new ones and then replaces world.toml atomically.
// Whenever the process or the machine stops, world.toml names a complete set of files; the leftovers
// are removed by the next save.
namespace vf::world {

// 1: voxels only (ADR-042). 2: may name a state file (ADR-076). Both are read, 2 is written.
constexpr i64 kSaveFormatVersion = 2;
constexpr std::string_view kSaveManifest = "world.toml";

struct SavedRegion {
    IVec3 coord;
    u32 generation = 0;
    u32 chunks = 0;
};

// Where the chunks that are not in the save come from. Empty terrain: from nowhere.
struct SavedGenerator {
    std::string terrain; // "core:hills"
    u64 seed = 0;
    u64 fingerprint = 0; // of the recipe: another one would not fit to the saved chunks
};

struct SavedPack {
    std::string name, version;
    bool operator==(const SavedPack&) const = default;
};

struct SaveManifest {
    std::string name;
    u64 seed = 0;
    u64 tick = 0;
    u32 generation = 0;               // number of this save, grows by one or more
    std::vector<SavedRegion> regions; // by Y, Z, X
    SavedGenerator generator;
    u32 state = 0;                  // number of the save that wrote the state file; 0: voxels only
    std::vector<SavedPack> packs{}; // the content it was played with; none: from before ADR-091
};

std::string manifest_to_toml(const SaveManifest& m);
[[nodiscard]] bool manifest_from_toml(std::string_view text, std::string_view path, SaveManifest* out,
                                      std::string* error);
[[nodiscard]] bool read_manifest(std::string_view dir, SaveManifest* out, std::string* error);

struct WorldSnapshot {
    std::vector<ChunkSnapshot> chunks;
    std::vector<ChannelDesc> channels;
};

// The unsaved chunks (or all modified ones; generated chunks are made again from the seed), loaded
// and parked, as they are now, and marks them as saved. The cost is a pointer per
// channel: the data itself is copied only when a chunk is edited while the save runs.
WorldSnapshot take_snapshot(VoxelWorld& world, bool all);
// After a failed save: these chunks still need saving.
void mark_unsaved(VoxelWorld& world, const WorldSnapshot& snapshot);

struct SaveResult {
    SaveManifest manifest;
    u64 bytes = 0; // written
    u32 regions = 0;
    u32 chunks = 0;
};

struct SaveRequest {
    std::string dir;
    SaveManifest meta;       // name, seed, tick, generator
    u32 base_generation = 0; // > 0: add to this save; 0: the snapshot is the whole world
    bool overwrite = false;  // base 0: may replace another save in `dir`
    const VoxelRegistry* registry = nullptr;
    std::string state;               // contents of the state file; empty: the save has none
    bool stop_before_commit = false; // tests: as if the process died just before the switch
};

// Runs on any thread; `pool` (may be null) encodes regions in parallel.
[[nodiscard]] bool write_save(const SaveRequest& request, const WorldSnapshot& snapshot, jobs::Pool* pool,
                              SaveResult* out, std::string* error);

struct LoadedWorld {
    SaveManifest manifest;
    std::vector<std::unique_ptr<Chunk>> chunks; // by region
    std::string state;                          // contents of the state file; empty: none
    std::vector<std::string> missing;           // allow_missing: what was replaced or dropped
    std::vector<std::string> lost;              // of them the voxel states
};

// Reads and checks the whole save; the running world is not touched.
[[nodiscard]] bool read_save(std::string_view dir, const DecodeContext& ctx, WorldHeight height,
                             jobs::Pool* pool, LoadedWorld* out, std::string* error);

} // namespace vf::world
