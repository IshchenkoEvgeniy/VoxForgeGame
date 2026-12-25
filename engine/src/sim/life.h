#pragma once

#include "core/math.h"
#include "core/types.h"
#include "world/edits.h"
#include "world/light.h"
#include "world/voxel_registry.h"

#include <map>
#include <span>
#include <string>
#include <vector>

namespace vf::jobs {
class Pool;
}
namespace vf::world {
class VoxelWorld;
class Chunk;
} // namespace vf::world

// Blocks that change by themselves (docs/architecture/06-world-systems.md, "Живые блоки"; ADR-088): the
// rules `changes` of the voxel types. Every chunk with such blocks has a beat every kBeat ticks. Whether a
// rule strikes depends only on the seed, the place and the number of the beat, so a chunk that comes back
// makes up for the beats it missed and ends as if it had been loaded all the time.
namespace vf::sim {

class Life {
  public:
    static constexpr u32 kBeat = 32;           // ticks
    static constexpr u32 kChunksPerTick = 256; // the rest waits for its next beat and makes up for it
    static constexpr i64 kMaxMissed = 1 << 16; // beats, 19 hours at 30 ticks per second

    struct Growth { // a rule with a structure struck: the caller builds it
        IVec3 pos;
        u32 was;  // the state that grows
        u32 what; // index into structures()
        u64 luck;
    };

    // Resolves the rules; collects every error.
    [[nodiscard]] bool load(const world::VoxelRegistry& registry, u32 tick_rate,
                            std::vector<std::string>* errors);
    bool any() const { return m_any; }
    const std::vector<std::string>& structures() const { return m_structures; }

    void arrive(world::VoxelWorld& w, u64 chunk_key, u64 tick);
    void look_at_all(world::VoxelWorld& w, u64 tick);
    void wake(world::VoxelWorld& w, const world::ChangeLog& log, u64 tick);
    bool tracks(u64 chunk_key) const;
    // The chunks whose beat is now. Their changes go to `out`, structures to `grown`.
    // `raining`: under the open sky; for rules with `rain`, which count only for the beat of now.
    void step(world::VoxelWorld& w, std::span<const world::LightTraits> light, u64 seed, u64 tick,
              jobs::Pool* pool, world::EditBuffer* out, std::vector<Growth>* grown, bool raining = false);
    // The next `beats` beats of the blocks in the box at once, without neighbours changing meanwhile.
    void hurry(world::VoxelWorld& w, std::span<const world::LightTraits> light, u64 seed, u64 tick,
               const IBox& box, i64 beats, jobs::Pool* pool, world::EditBuffer* out,
               std::vector<Growth>* grown);
    void clear();

    usize chunks() const;
    u64 beats() const { return m_beats_done; }
    u64 changed() const { return m_changed; }

  private:
    enum class Act : u8 { Turn, Grow, Spread, Burn, Ignite, Alone };
    struct Rule {
        Act act = Act::Turn;
        u64 chance = 0; // of 2^32 per beat
        i32 light = -1, dark = -1, covered = -1, rain = -1;
        i32 on = -1, near = -1, far = -1, target = -1; // sets of states
        i32 within = 4;
        u32 to = 0; // Ignite: the fire; Grow: the structure
    };
    struct StateRule { // a rule as it is for one state
        u32 rule;
        u32 to;
    };
    struct Found {
        std::vector<world::VoxelEdit> edits;
        std::vector<Growth> grown;
        bool alone = false; // still blocks without support
    };
    struct Task {
        world::Chunk* chunk;
        i64 first, last; // beats
        bool disturbed;
        IBox box;  // of the voxels to look at
        bool once; // the last beat also touches neighbours
        Found found;
    };
    struct Entry {
        bool disturbed = false; // support may be missing
    };
    struct Job;
    class Reader;

    static u32 phase_of(u64 key);
    u8 kinds_in(const world::Chunk& c) const;
    void run(Task& t, const Job& job) const;
    void run_cell(Reader& r, Task& t, u64 seed, IVec3 p, u32 state) const;
    void run_alone(Reader& r, Task& t, u64 seed, const u16* states) const;
    bool holds(Reader& r, const Rule& rule, IVec3 p) const;
    bool in(i32 set, u32 state) const { return (m_sets[static_cast<usize>(set)][state]) != 0; }
    void finish(std::vector<Task>& tasks, world::EditBuffer* out, std::vector<Growth>* grown);

    bool m_any = false;
    std::vector<Rule> m_rules;
    std::vector<StateRule> m_state_rules;
    std::vector<std::pair<u32, u32>> m_of; // by state: first and count in m_state_rules
    std::vector<u8> m_kinds;               // by state: kActive, kAlone
    std::vector<u8> m_flammable;           // by state, percent
    std::vector<u8> m_support;             // by state: some rule needs it
    std::vector<std::vector<u8>> m_sets;   // [set][state]
    std::vector<std::string> m_structures;
    std::map<u64, Entry> m_chunks[kBeat]; // by phase and key
    std::vector<Task> m_tasks;            // reused
    u64 m_beats_done = 0, m_changed = 0;
};

} // namespace vf::sim
