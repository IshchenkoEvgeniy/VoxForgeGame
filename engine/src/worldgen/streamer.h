#pragma once

#include "core/types.h"
#include "jobs/pool.h"
#include "world/voxel_world.h"
#include "worldgen/terrain.h"

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Decides which chunks are loaded (docs/architecture/04-voxel-world.md, "Стриминг"; ADR-043).
// Sources of interest name what must be near them; chunks are generated in the background, nearest
// first, and leave when no source wants them.
//
// Deterministic: a chunk requested in tick T enters the world in tick T + kLatency on any number of
// threads; if its job is late, the tick waits. All work per tick is bounded.
namespace vf::worldgen {

constexpr u32 kLatency = 4;       // ticks between request and arrival
constexpr u32 kLoadsPerTick = 32; // requested chunks
constexpr u32 kUnloadsPerTick = 64;
constexpr u32 kScanPerTick = 4096; // examined positions, for loading and for unloading
constexpr i32 kKeepMargin = 2;     // chunks beyond the radius before one is unloaded
constexpr u32 kMaxSources = 32;
constexpr i32 kMaxRadius = 64;
constexpr u32 kMaxWanted = 1u << 17; // chunks of all sources together: bounds the memory

struct Interest {
    std::string name;
    IVec3 pos{};                // voxel
    i32 radius = 0, height = 0; // chunks: horizontal, and up and down
};

struct StreamStats {
    u64 generated = 0, unloaded = 0, parked = 0, restored = 0, cancelled = 0;
};

class Streamer {
  public:
    Streamer() = default;
    Streamer(const Streamer&) = delete;
    Streamer& operator=(const Streamer&) = delete;

    // `terrain` (nullptr: nothing is generated) must outlive the streamer. Drops chunks in flight.
    void set_generator(const Terrain* terrain, u64 seed, jobs::Pool& pool);
    // The contents of the world were replaced: drops chunks in flight and looks at everything again.
    void restart(jobs::Pool& pool);
    const Terrain* terrain() const { return m_terrain; }
    u64 seed() const { return m_seed; }

    // Adds a source or changes the one with this name.
    [[nodiscard]] bool set_source(const Interest& s, std::string* error);
    bool remove_source(std::string_view name);
    std::vector<Interest> sources() const; // by name

    // Start of a simulation tick, main thread.
    void tick(world::VoxelWorld& world, jobs::Pool& pool);
    // Loads all chunks of the box (in chunks) now; returns the number of new ones. Main thread.
    u32 load_box(world::VoxelWorld& world, jobs::Pool& pool, const IBox& chunks);

    u32 in_flight() const { return static_cast<u32>(m_flying.size()); }
    bool idle() const; // every wanted chunk is loaded
    const StreamStats& stats() const { return m_stats; }

  private:
    struct Source {
        Interest interest;
        IVec3 chunk{};
        std::vector<IVec3> offsets; // of the wanted chunks, nearest first
        usize cursor = 0;           // offsets before it are loaded or in flight
    };
    struct Job {
        const Terrain* terrain = nullptr;
        const world::ChannelRegistry* channels = nullptr;
        u64 seed = 0;
        IVec3 coord{};
        std::atomic<bool> cancelled{false};
        std::unique_ptr<world::Chunk> chunk;
        u64 handle = 0;
    };

    void land(world::VoxelWorld& world, jobs::Pool& pool);
    void cancel_unwanted();
    void unload(world::VoxelWorld& world);
    void request(world::VoxelWorld& world, jobs::Pool& pool);
    bool wanted(IVec3 chunk, i32 margin) const;
    void rewind();

    const Terrain* m_terrain = nullptr;
    u64 m_seed = 0;
    // Jobs must not read the registry of the engine: a hot reload may add channels meanwhile.
    world::ChannelRegistry m_channels;
    std::vector<Source> m_sources; // by name
    bool m_moved = false;          // a source changed since the last tick
    std::vector<std::unique_ptr<Job>> m_batches[kLatency];
    std::unordered_set<u64> m_flying; // keys of requested chunks; only looked up
    u64 m_tick = 0;
    u32 m_unload_slot = 0;
    StreamStats m_stats;
};

} // namespace vf::worldgen
