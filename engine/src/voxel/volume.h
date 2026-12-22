#pragma once

#include "core/math.h"
#include "core/types.h"
#include "voxel/brick.h"

#include <unordered_map>
#include <unordered_set>
#include <vector>

// Sparse volume of u16 voxels: a map of 32³ bricks. An empty brick costs nothing (it is not
// stored), a uniform one 4 bytes of payload. Used by model parts (phase 3); world chunks reuse
// Brick (phase 4). docs/architecture/11-voxel-editor.md, "Модель данных".
namespace vf::voxel {

// Voxel coordinates must lie in [-kCoordLimit, kCoordLimit): brick keys pack 21 bits per axis.
constexpr i32 kCoordLimit = 1 << 25;

constexpr IVec3 brick_of(IVec3 p) {
    return {p.x >> kBrickShift, p.y >> kBrickShift, p.z >> kBrickShift};
}
constexpr bool in_range(IVec3 p) {
    return p.x >= -kCoordLimit && p.x < kCoordLimit && p.y >= -kCoordLimit && p.y < kCoordLimit &&
           p.z >= -kCoordLimit && p.z < kCoordLimit;
}
// Y-major key: sorting keys orders bricks by Y, then Z, then X (the same order as inside a brick).
constexpr u64 brick_key(IVec3 b) {
    constexpr u64 kBias = u64{1} << 20;
    constexpr u64 kMask = (u64{1} << 21) - 1;
    return ((static_cast<u64>(b.y) + kBias) & kMask) << 42 | ((static_cast<u64>(b.z) + kBias) & kMask) << 21 |
           ((static_cast<u64>(b.x) + kBias) & kMask);
}
constexpr IVec3 brick_from_key(u64 key) {
    constexpr i64 kBias = i64{1} << 20;
    constexpr u64 kMask = (u64{1} << 21) - 1;
    return {static_cast<i32>(static_cast<i64>(key & kMask) - kBias),
            static_cast<i32>(static_cast<i64>((key >> 42) & kMask) - kBias),
            static_cast<i32>(static_cast<i64>((key >> 21) & kMask) - kBias)};
}

// Records the state of every brick before its first write while attached to a volume: the basis
// of undo (docs/architecture/11-voxel-editor.md: undo stores brick deltas, not model snapshots).
struct BrickJournal {
    struct Entry {
        u64 key;
        bool existed; // false: the brick was empty (absent) before
        Brick before;
    };
    std::vector<Entry> entries; // in order of first touch
    std::unordered_set<u64> touched;

    bool empty() const { return entries.empty(); }
    void clear() {
        entries.clear();
        touched.clear();
    }
};

class Volume {
  public:
    u16 get(IVec3 p) const;
    // Writes one voxel, returns the previous value.
    u16 set(IVec3 p, u16 value);
    void fill_box(const IBox& box, u16 value);
    // Copies `box` into `out` (box.volume() values): X fastest, then Z, then Y, like a brick.
    void read_box(const IBox& box, u16* out) const;
    // Calls `fn(IVec3 p, u16 old) -> u16` for every voxel of `box` (bricks in key order, voxels in
    // brick order) and writes the values that changed. With `skip_empty`, voxels of absent (empty)
    // bricks are not visited. Returns the number of changed voxels.
    template <class F> u64 apply_box(const IBox& box, bool skip_empty, F&& fn);
    // Read-only: calls `fn(IVec3 p, u16 value)` for every voxel of `box` that lies in a stored
    // (non-empty) brick, in the same order as apply_box.
    template <class F> void visit_box(const IBox& box, F&& fn) const;

    u64 count() const { return m_count; } // non-empty voxels
    usize brick_count() const { return m_bricks.size(); }
    usize memory_bytes() const;
    IBox bounds() const; // tight box of non-empty voxels; none() if empty
    // Content hash: equal voxels give equal hashes whatever the storage modes and history.
    u64 hash(u64 seed = 0) const;
    void compact(); // canonical form of every brick (before save)
    void clear();

    const Brick* find_brick(IVec3 brick) const;
    // Replaces a whole brick (load, undo). An empty brick is removed.
    void put_brick(IVec3 brick, Brick b);
    // Brick coordinates in key order (Y, Z, X): deterministic iteration.
    std::vector<IVec3> sorted_bricks() const;

    // While attached, the first write to each brick saves its previous state into the journal.
    void attach_journal(BrickJournal* journal) { m_journal = journal; }
    BrickJournal* journal() const { return m_journal; }

    // Change tracking for renderers (the viewport remeshes only changed bricks, chapter 11): while
    // on, every brick written (or created, removed, replaced) is remembered until take_changes.
    // Turning it on counts every stored brick as changed. Bounded by the number of bricks.
    void track_changes(bool on);
    bool tracking_changes() const { return m_track_changes; }
    // Identity of the content: changes after every write, never repeats within the process, so an
    // equal revision means equal voxels (a copy keeps it). Key of results derived from the volume
    // (model/evaluate.h). Main thread only.
    u64 revision() const;
    // Keys of the changed bricks in key order; the set is emptied.
    void take_changes(std::vector<u64>* out);

  private:
    Brick& brick_for_write(u64 key);
    void after_write(u64 key, Brick& b, u32 nonzero_before);

    std::unordered_map<u64, Brick> m_bricks; // never iterated for results: see sorted_bricks
    u64 m_count = 0;
    BrickJournal* m_journal = nullptr;
    std::unordered_set<u64> m_changed; // see track_changes
    bool m_track_changes = false;
    mutable u64 m_revision = 0; // 0: written since the last revision()
};

template <class F> u64 Volume::apply_box(const IBox& box, bool skip_empty, F&& fn) {
    if (box.empty()) {
        return 0;
    }
    u64 changed = 0;
    const IVec3 b0 = brick_of(box.min), b1 = brick_of(box.max);
    for (i32 by = b0.y; by <= b1.y; ++by) {
        for (i32 bz = b0.z; bz <= b1.z; ++bz) {
            for (i32 bx = b0.x; bx <= b1.x; ++bx) {
                const u64 key = brick_key({bx, by, bz});
                const auto it = m_bricks.find(key);
                if (it == m_bricks.end() && skip_empty) {
                    continue;
                }
                Brick* b = it == m_bricks.end() ? nullptr : &it->second;
                bool writable = false;
                u32 before = 0;
                const IVec3 origin{bx * kBrickSize, by * kBrickSize, bz * kBrickSize};
                const IBox part = box.intersect({origin, origin + IVec3{kBrickMask, kBrickMask, kBrickMask}});
                for (i32 y = part.min.y; y <= part.max.y; ++y) {
                    for (i32 z = part.min.z; z <= part.max.z; ++z) {
                        for (i32 x = part.min.x; x <= part.max.x; ++x) {
                            const u32 idx = local_index(static_cast<u32>(x & kBrickMask),
                                                        static_cast<u32>(y & kBrickMask),
                                                        static_cast<u32>(z & kBrickMask));
                            const u16 old = b ? b->get(idx) : u16{0};
                            const u16 v = fn(IVec3{x, y, z}, old);
                            if (v == old) {
                                continue;
                            }
                            if (!writable) {
                                b = &brick_for_write(key);
                                before = b->count_nonzero();
                                writable = true;
                            }
                            b->set(idx, v);
                            ++changed;
                        }
                    }
                }
                if (writable) {
                    after_write(key, *b, before);
                }
            }
        }
    }
    return changed;
}

template <class F> void Volume::visit_box(const IBox& box, F&& fn) const {
    if (box.empty()) {
        return;
    }
    const IVec3 b0 = brick_of(box.min), b1 = brick_of(box.max);
    for (i32 by = b0.y; by <= b1.y; ++by) {
        for (i32 bz = b0.z; bz <= b1.z; ++bz) {
            for (i32 bx = b0.x; bx <= b1.x; ++bx) {
                const auto it = m_bricks.find(brick_key({bx, by, bz}));
                if (it == m_bricks.end()) {
                    continue;
                }
                const Brick& b = it->second;
                const IVec3 origin{bx * kBrickSize, by * kBrickSize, bz * kBrickSize};
                const IBox part = box.intersect({origin, origin + IVec3{kBrickMask, kBrickMask, kBrickMask}});
                for (i32 y = part.min.y; y <= part.max.y; ++y) {
                    for (i32 z = part.min.z; z <= part.max.z; ++z) {
                        for (i32 x = part.min.x; x <= part.max.x; ++x) {
                            fn(IVec3{x, y, z}, b.get(local_index(static_cast<u32>(x & kBrickMask),
                                                                 static_cast<u32>(y & kBrickMask),
                                                                 static_cast<u32>(z & kBrickMask))));
                        }
                    }
                }
            }
        }
    }
}

} // namespace vf::voxel
