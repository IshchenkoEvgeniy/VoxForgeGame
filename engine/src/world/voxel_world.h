#pragma once

#include "core/math.h"
#include "core/types.h"
#include "voxel/brick.h"
#include "voxel/volume.h"
#include "world/channel.h"
#include "world/voxel_registry.h"

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// Loaded chunks of one world (docs/architecture/04-voxel-world.md). Holds data only: edits come
// through edit buffers at sync points, streaming decides what is loaded.
namespace vf::world {

// Voxel height limits, inclusive; aligned to whole chunks.
struct WorldHeight {
    i32 min_y = -1024;
    i32 max_y = 1023;
};

// Stays safe after the chunk is unloaded: resolve() then returns nullptr.
struct ChunkHandle {
    u32 slot = 0;
    u32 generation = 0; // 0: never valid
    bool valid() const { return generation != 0; }
    friend bool operator==(ChunkHandle, ChunkHandle) = default;
};

// 32³ voxels in all channels. A channel that is default everywhere takes no storage. Different
// chunks may be written from different threads; one chunk has one writer at a time.
class Chunk {
  public:
    explicit Chunk(IVec3 coord) : m_coord(coord) {}

    IVec3 coord() const { return m_coord; } // in chunks, not voxels

    u32 get(const ChannelRegistry& channels, ChannelId ch, u32 idx) const;
    // Writes one voxel, returns the previous value. `value` must fit into the channel.
    u32 exchange(const ChannelRegistry& channels, ChannelId ch, u32 idx, u32 value);
    // Returns the number of changed voxels.
    u32 fill(const ChannelRegistry& channels, ChannelId ch, const voxel::LocalBox& box, u32 value);
    u32 count_equal(const ChannelRegistry& channels, ChannelId ch, const voxel::LocalBox& box,
                    u32 value) const;
    // After this different channels of the chunk may be written from different threads.
    void reserve_channels(u32 count) {
        if (m_channels.size() < count) {
            m_channels.resize(count);
        }
    }
    // nullptr: the channel is default everywhere.
    const ChannelData* channel(ChannelId ch) const {
        return ch < m_channels.size() ? m_channels[ch].get() : nullptr;
    }
    // Shares the channel with a background save: the chunk copies it before the next write.
    std::shared_ptr<const ChannelData> share(ChannelId ch) const {
        return ch < m_channels.size() ? m_channels[ch] : nullptr;
    }
    // Replaces a channel by kBrickVolume values (loading). Does not make the chunk unsaved.
    void assign(const ChannelRegistry& channels, ChannelId ch, const u32* values);
    usize memory_bytes() const;

    // Saved channels changed since the last save.
    bool unsaved() const { return m_unsaved.load(std::memory_order_relaxed); }
    void set_unsaved(bool v) {
        m_unsaved.store(v, std::memory_order_relaxed);
        if (v) {
            set_modified();
        }
    }
    // Differs (or may differ) from what the generator makes: belongs into a save and must not be
    // thrown away. Unsaved chunks are always modified.
    bool modified() const { return m_modified.load(std::memory_order_relaxed); }
    void set_modified() { m_modified.store(true, std::memory_order_relaxed); }

    // The tick up to which the chunk has lived (sim/life.h); 0: unknown. Saved with it, but alone no
    // reason to save it: the beats since then give the same again.
    u64 lived() const { return m_lived; }
    void set_lived(u64 tick) { m_lived = tick; }

  private:
    ChannelData& for_write(const ChannelRegistry& channels, ChannelId ch);
    void drop_if_default(ChannelId ch);
    void touched(const ChannelRegistry& channels, ChannelId ch) {
        if (!unsaved() && !channels[ch].derived) {
            set_unsaved(true);
        }
    }

    IVec3 m_coord;
    u64 m_lived = 0;
    std::vector<std::shared_ptr<ChannelData>> m_channels;
    std::atomic<bool> m_modified{false};
    std::atomic<bool> m_unsaved{false}; // atomic: channels of one chunk are edited in parallel
};

class VoxelWorld {
  public:
    // `channels` must outlive the world; channels may be added later.
    explicit VoxelWorld(const ChannelRegistry& channels, WorldHeight height = {});

    const ChannelRegistry& channels() const { return m_registry; }
    WorldHeight height() const { return m_height; }

    static constexpr IVec3 chunk_of(IVec3 p) {
        return {p.x >> voxel::kBrickShift, p.y >> voxel::kBrickShift, p.z >> voxel::kBrickShift};
    }
    // The position is addressable: inside the height limits and the chunk key range.
    bool in_world(IVec3 p) const;

    // Loads a chunk with default contents; an already loaded chunk is returned as it is. Invalid
    // handle outside of the world.
    ChunkHandle create_chunk(IVec3 chunk);
    bool remove_chunk(ChunkHandle h);
    void clear(); // unloads everything, old handles stop resolving
    // Adds a loaded chunk; its place must be free (nothing loaded or parked) and inside the world.
    [[nodiscard]] bool insert_chunk(std::unique_ptr<Chunk> chunk);
    ChunkHandle find_chunk(IVec3 chunk) const; // invalid if not loaded
    bool chunk_in_world(IVec3 chunk) const;    // the chunk may be loaded
    // Parked chunks are not loaded (reads and edits do not see them) but keep their contents, which
    // still belong to saves and to the hash. For modified chunks that nobody needs right now.
    void park_chunk(ChunkHandle h);
    bool unpark_chunk(IVec3 chunk); // false if it is not parked
    u32 parked_count() const { return static_cast<u32>(m_parked.size()); }
    usize parked_bytes() const;
    // Loaded and parked, by Y, Z, X.
    // Calls fn(Chunk&) for loaded and parked chunks in no useful order.
    template <class F> void for_all(F&& fn) {
        for (Slot& s : m_slots) {
            if (s.chunk) {
                fn(*s.chunk);
            }
        }
        for (auto& [key, c] : m_parked) {
            fn(*c);
        }
    }
    std::vector<const Chunk*> all_chunks() const;
    Chunk* find_any(IVec3 chunk); // loaded or parked
    // All loaded chunks lie in slots [0, slot_count()); the handle of a free slot does not resolve.
    u32 slot_count() const { return static_cast<u32>(m_slots.size()); }
    ChunkHandle handle_at(u32 slot) const {
        return slot < m_slots.size() ? ChunkHandle{slot, m_slots[slot].generation} : ChunkHandle{};
    }
    // The pointer is valid until the chunk is removed: do not keep it, keep the handle.
    Chunk* resolve(ChunkHandle h);
    const Chunk* resolve(ChunkHandle h) const;
    u32 chunk_count() const { return static_cast<u32>(m_by_key.size()); }
    std::vector<ChunkHandle> sorted_chunks() const; // by Y, Z, X: deterministic order

    // Calls fn(ChunkHandle, const Chunk&, const IBox& part) for every loaded chunk that `box` (in the
    // coordinate range) touches, by Y, Z, X. The cost is bounded by the number of loaded chunks.
    template <class F> void for_loaded(const IBox& box, F&& fn) const;
    bool box_loaded(const IBox& box) const;

    // False if the voxel is not loaded (`out` is untouched).
    bool get(IVec3 p, ChannelId ch, u32* out) const;
    bool set(IVec3 p, ChannelId ch, u32 value, u32* old = nullptr);
    // Copies `box` to `out` (box.volume() values): X fastest, then Z, then Y. Voxels that are not
    // loaded read as the channel default. Returns true if the whole box is loaded.
    bool read_box(const IBox& box, ChannelId ch, u32* out) const;
    // Fills the loaded part of `box`. Returns true if the whole box is loaded.
    bool fill_box(const IBox& box, ChannelId ch, u32 value);

    // For whoever draws the world: chunks whose blocks changed or that came or went since the last
    // call, by key, each once. The first call, and one after far too many changes, returns true:
    // look at everything again. Nothing is remembered before the first call. Main thread.
    struct ChunkChange {
        u64 key;
        u32 near; // bit (dy + 1) * 9 + (dz + 1) * 3 + dx + 1: a change touches this neighbour
        u32 lit;  // the same for neighbours that light from the change can reach (15 voxels)
    };
    static constexpr u32 kAllNear = (1u << 27) - 1;
    bool take_changes(std::vector<ChunkChange>* out);
    // `box`: what changed inside the chunk.
    void mark_changed(IVec3 chunk, const voxel::LocalBox& box = {0, 0, 0, 31, 31, 31}) {
        if (m_tracking) {
            mark(chunk, box);
        }
    }

    // For what lives in chunks: chunks that became loaded since the last call, by key. Returns true if
    // there were too many to remember: look at everything. Main thread.
    bool take_arrivals(std::vector<u64>* out);
    // The same for chunks that are not loaded any more (parked or thrown away).
    bool take_departures(std::vector<u64>* out);

    usize memory_bytes() const;
    // Contents of the saved (not derived) channels, loaded and parked. Independent of storage and edit
    // history; chunks that hold only defaults do not count.
    // `modified_only`: what a save holds; generated chunks come from the recipe again.
    u64 hash(u64 seed = 0, bool modified_only = false) const;

  private:
    struct Slot {
        u32 generation = 1;
        std::unique_ptr<Chunk> chunk;
    };
    u32 add_slot(std::unique_ptr<Chunk> chunk);
    void mark(IVec3 chunk, const voxel::LocalBox& box);
    void release_slot(u32 slot);
    const Chunk* chunk_at(IVec3 chunk) const;
    Chunk* chunk_at(IVec3 chunk);

    const ChannelRegistry& m_registry;
    WorldHeight m_height;
    std::vector<Slot> m_slots;
    std::vector<u32> m_free;
    std::map<u64, std::unique_ptr<Chunk>> m_parked;
    bool m_tracking = false, m_all_changed = false;
    std::unordered_map<u64, ChunkChange> m_changed; // bounded by kMaxTracked
    std::vector<u64> m_arrivals;                    // bounded by kMaxArrivals
    bool m_all_arrived = false;
    std::vector<u64> m_departures; // bounded like m_arrivals
    bool m_all_departed = false;
    void depart(u64 key);
    std::unordered_map<u64, u32> m_by_key; // never iterated for results: see sorted_chunks
};

template <class F> void VoxelWorld::for_loaded(const IBox& box, F&& fn) const {
    if (box.empty()) {
        return;
    }
    const auto visit = [&](ChunkHandle h) {
        const Chunk& c = *resolve(h);
        const IVec3 o{c.coord().x * voxel::kBrickSize, c.coord().y * voxel::kBrickSize,
                      c.coord().z * voxel::kBrickSize};
        const IBox part =
            box.intersect({o, o + IVec3{voxel::kBrickMask, voxel::kBrickMask, voxel::kBrickMask}});
        if (!part.empty()) {
            fn(h, c, part);
        }
    };
    const IBox chunks{chunk_of(box.min), chunk_of(box.max)};
    const IVec3 s = chunks.size();
    if (static_cast<f64>(s.x) * s.y * s.z > static_cast<f64>(chunk_count())) {
        for (const ChunkHandle h : sorted_chunks()) {
            visit(h);
        }
        return;
    }
    for (i32 y = chunks.min.y; y <= chunks.max.y; ++y) {
        for (i32 z = chunks.min.z; z <= chunks.max.z; ++z) {
            for (i32 x = chunks.min.x; x <= chunks.max.x; ++x) {
                if (const ChunkHandle h = find_chunk({x, y, z}); h.valid()) {
                    visit(h);
                }
            }
        }
    }
}

struct VoxelRayHit {
    IVec3 voxel{};
    u32 face = 6;     // entered through: 0..5 = +X -X +Y -Y +Z -Z; 6 = the ray starts inside
    f64 distance = 0; // to the entry point
    VoxelState state = kAir;
};

// First voxel on the ray that is neither air nor fluid (DDA). Chunks that are not loaded count as
// air. `dir` need not be unit; the origin must be in the coordinate range.
bool raycast(const VoxelWorld& world, const VoxelRegistry& registry, const f64 origin[3], const f64 dir[3],
             f64 max_distance, VoxelRayHit* hit);

} // namespace vf::world
