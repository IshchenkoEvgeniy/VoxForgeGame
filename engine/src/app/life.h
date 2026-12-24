#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"
#include "sim/life.h"
#include "worldgen/terrain.h"

#include <string>
#include <vector>

struct VfEngine;

// Blocks that change by themselves in the tick, and what a chunk or an entity slept through
// (docs/architecture/06-world-systems.md, "Живые блоки"; ADR-088).
namespace vf {

struct LifeRuntime {
    sim::Life life;
    world::ChangeLog log; // what it has not looked at yet
    world::EditBuffer edits;
    std::vector<sim::Life::Growth> grown;
    std::vector<const std::vector<worldgen::Structure>*> structures; // by Growth::what
    worldgen::StructureSet all_structures;
    u64 grown_total = 0, no_room = 0;
    // core:chunk_loaded, core:chunk_unloaded, core:woke; registered with the entity types
    VfEventId loaded = 0, unloaded = 0, woke = 0;
    std::vector<u64> departures;
};

// The rules of the types, and in `grown` the structures (of `all`) that they grow into.
[[nodiscard]] bool load_life(const world::VoxelRegistry& registry, u32 tick_rate,
                             const worldgen::StructureSet& all, sim::Life* life,
                             std::vector<const std::vector<worldgen::Structure>*>* grown,
                             std::vector<std::string>* errors);
// Start of a tick: chunks that came and went since the last one, for the living blocks and as events.
// Fills EntityRuntime::arrivals; returns true if there were too many to list.
bool chunks_changed(VfEngine& e);
void run_life(VfEngine& e); // before the phase WorldUpdate
struct HurryResult {
    u64 changed = 0, grown = 0;
};
HurryResult hurry_life(VfEngine& e, const IBox& box, f64 seconds); // world.grow

} // namespace vf
