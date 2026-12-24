#pragma once

#include "core/math.h"
#include "core/types.h"
#include "jobs/pool.h"
#include "world/voxel_world.h"

#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

// Voxel edits (docs/architecture/04-voxel-world.md, "Правки вокселей", ADR-041): systems and
// commands fill edit buffers, a sync point applies them in parallel by chunk, and change logs
// remember what the subscribers have not seen yet.
namespace vf::world {

struct VoxelEdit {
    IVec3 pos;
    ChannelId channel;
    u32 value;
};

struct BoxEdit {
    IBox box;
    ChannelId channel;
    u32 value;
};

// Edits in the order they were made. Positions must be in the voxel coordinate range.
class EditBuffer {
  public:
    void add(const VoxelEdit* edits, u32 n);
    void fill(const BoxEdit& edit);
    void clear(); // keeps the memory
    bool empty() const { return m_runs.empty(); }
    usize size() const { return m_points.size() + m_boxes.size(); }

  private:
    friend class EditApplier;
    struct Run { // consecutive edits of one kind
        bool boxes;
        u32 first, count;
    };
    std::vector<VoxelEdit> m_points;
    std::vector<BoxEdit> m_boxes;
    std::vector<Run> m_runs;
};

struct VoxelChange {
    IVec3 pos;
    ChannelId channel;
    u32 old_value, new_value;
};

// What changed since the last clear, as "value before" per touched chunk and channel. Bounded by
// the size of the touched chunks, however many edits hit them: a few old values are listed, many
// become a copy of the channel. Several edits of a voxel give one change; an edit that was undone
// gives none.
class ChangeLog {
  public:
    static constexpr u32 kMaxListed = 1024;
    static constexpr u32 kBatch = 4096; // most changes per call of `fn`

    bool empty() const { return m_entries.empty(); }
    void clear() { m_entries.clear(); }

    // Calls fn(const VoxelChange*, u32 n) -> bool (false stops) for the channels of the bit mask,
    // ordered by chunk (Y, Z, X), channel and voxel. Chunks unloaded in the meantime are skipped.
    template <class F> void deliver(const VoxelWorld& world, u64 channels, F&& fn) const {
        deliver_where(world, channels, [](u64) { return true; }, fn);
    }
    // Only of the chunks (by key) that want(key) picks: the others are not even unpacked.
    template <class W, class F>
    void deliver_where(const VoxelWorld& world, u64 channels, W&& want, F&& fn) const {
        std::vector<VoxelChange> batch;
        for (const Entry* e : sorted()) {
            if (!(channels >> e->channel & 1) || !want(e->chunk_key)) {
                continue;
            }
            batch.clear();
            collect(world, *e, &batch);
            for (usize i = 0; i < batch.size(); i += kBatch) {
                if (!fn(batch.data() + i, static_cast<u32>(std::min<usize>(kBatch, batch.size() - i)))) {
                    return;
                }
            }
        }
    }

  private:
    friend class EditApplier;
    struct Old {
        u16 idx;
        u32 value;
    };
    struct Entry {
        ChunkHandle chunk;
        u64 chunk_key = 0;
        ChannelId channel = 0;
        std::vector<Old> olds;               // in order of writing; the first one per voxel counts
        std::unique_ptr<ChannelData> before; // replaces `olds` when there are many
    };
    Entry& entry(ChunkHandle chunk, u64 chunk_key, ChannelId channel);
    static void to_copy(Entry& e, const Chunk& chunk, const ChannelRegistry& channels);
    std::vector<const Entry*> sorted() const;
    static void collect(const VoxelWorld& world, const Entry& e, std::vector<VoxelChange>* out);

    std::unordered_map<u64, Entry> m_entries; // by slot and channel; delivered through sorted()
};

struct EditStats {
    u64 changed = 0;    // voxel writes that changed a value
    u64 not_loaded = 0; // voxels of edits outside the loaded chunks: dropped
    u64 settled = 0;    // voxels that neighbour rules changed afterwards (app/voxels.h)
};

class EditApplier {
  public:
    struct LogTarget {
        ChangeLog* log;
        u64 channels; // bit mask of the channels to record
    };
    static constexpr u32 kMaxLogs = 12;

    // Applies the buffers in order: the last edit of a voxel wins. Chunks are independent, so they
    // are written in parallel and the result does not depend on the threads. `pool` may be null.
    EditStats apply(VoxelWorld& world, std::span<const EditBuffer* const> buffers,
                    std::span<const LogTarget> logs, jobs::Pool* pool);

  private:
    struct Item { // the part of one edit inside one chunk
        u32 unit;
        u32 value;
        voxel::LocalBox box;
        bool point;
    };
    struct Unit { // one channel of one chunk
        Chunk* chunk;
        ChannelId channel;
        u32 first, count;
        u64 changed;
        ChangeLog::Entry* logs[kMaxLogs];
        u32 log_count;
    };
    u32 unit_of(VoxelWorld& world, ChunkHandle h, ChannelId ch, std::span<const LogTarget> logs);
    void run_unit(Unit& u) const;

    // Kept between calls: no allocations in steady state.
    std::vector<Unit> m_units;
    std::unordered_map<u64, u32> m_unit_of;
    std::vector<Item> m_items, m_sorted;
    const ChannelRegistry* m_channels = nullptr;
};

} // namespace vf::world
