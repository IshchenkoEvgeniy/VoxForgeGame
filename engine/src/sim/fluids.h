#pragma once

#include "core/math.h"
#include "core/types.h"
#include "world/edits.h"
#include "world/voxel_registry.h"

#include <map>
#include <vector>

namespace vf::jobs {
class Pool;
}
namespace vf::world {
class VoxelWorld;
}

// Fluids that flow (docs/architecture/06-world-systems.md, "Жидкости"; ADR-079). A fluid is ordinary voxel
// states: a source, strengths 1..reach, falling. Only cells next to a change are looked at, so standing
// water costs nothing. Every cell of a step sees the world as it was before it: neither the order nor the
// number of threads matters.
namespace vf::sim {

class Fluids {
  public:
    static constexpr u32 kCellsPerTick = 8192;    // the rest waits: water gets slower, not the tick
    static constexpr usize kMaxPending = 1 << 20; // more are dropped and counted

    enum class Kind : u8 { Blocked, Open, Flow }; // Open: air and what a fluid washes away

    void load(const world::VoxelRegistry& registry);
    bool any() const { return !m_types.empty(); }
    // Looks at the cells around the changes of the log later: when their fluid moves next.
    void wake(const world::VoxelWorld& w, const world::ChangeLog& log, u64 tick);
    // At all fluids of the loaded chunks that may still move (a loaded save).
    void wake_all(const world::VoxelWorld& w, u64 tick);
    // What is due at `tick`, as edits.
    void step(const world::VoxelWorld& w, u64 tick, jobs::Pool* pool, world::EditBuffer* out);
    void clear();

    // Cells that wait for their time or for a chunk to load. 0: everything stands still.
    usize pending() const { return m_pending; }
    usize waiting() const { return m_waiting; } // of them: for a chunk
    u64 looked_at() const { return m_looked_at; }
    u64 changed() const { return m_changed; }
    u64 dropped() const { return m_dropped; }

  private:
    struct Type {
        u32 first = 0; // state of the source
        u32 reach = 7, every = 5;
        bool renews = false;
    };
    struct Look { // per state
        Kind kind = Kind::Blocked;
        u8 type = 0, level = 0; // 0: source, reach + 1: falling
    };
    struct Woken {
        u32 after; // ticks
        IVec3 pos;
    };
    struct Result {
        u32 state = 0;
        bool changes = false, waits = false;
        IVec3 chunk{}; // not loaded, when it waits
    };
    struct Bucket {
        std::vector<IVec3> cells;
        usize done = 0;
    };
    class Reader;
    Look look(u32 state) const { return m_looks[state]; }
    Result next(Reader& r, IVec3 p) const;
    u32 delay_of(Reader& r, IVec3 p) const; // 0: nothing can happen there
    bool has_fluid(const world::VoxelWorld& w, IVec3 chunk) const;
    void push(std::vector<Woken>* cells, u64 tick);

    std::vector<Type> m_types;
    std::vector<Look> m_looks;
    std::map<u64, Bucket> m_due;                 // by tick
    std::map<u64, std::vector<IVec3>> m_blocked; // by key of the chunk they wait for
    usize m_pending = 0, m_waiting = 0;
    u64 m_looked_at = 0, m_changed = 0, m_dropped = 0;
    std::vector<Woken> m_woken; // reused
    std::vector<IVec3> m_work;
    std::vector<Result> m_results;
};

} // namespace vf::sim
