#pragma once

#include "ecs/world.h"
#include "entity/state_file.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

// Entities and resources of a save (docs/architecture/08-persistence-content.md, ADR-076): from the
// running engine into entity::WorldState and back. Main thread, between ticks or in a command.
namespace vf {

struct StateCounts {
    u64 entities = 0; // awake and asleep
    u64 asleep = 0;
    u64 left_out = 0; // living without core:persistent: not part of the world
    u64 resources = 0;
};

// Gives new entities their numbers first. Costs a copy of what lives and a pointer per chunk with sleepers.
entity::WorldState capture_state(VfEngine& e, StateCounts* counts);

// Names of used components and resources that the engine does not have now.
void check_state(VfEngine& e, const entity::WorldState& state, std::vector<std::string>* missing);

// Replaces all entities, the resources in `state` and what sleeps. Fields that content packs or the
// player's files have set keep their values. Unknown names are left out. `same_world`: sources of interest
// and the camera stay with their entities, found by number.
StateCounts apply_state(VfEngine& e, entity::WorldState&& state, bool same_world);

// No entities, the clocks at rest, the resources of the game as at the start (configured fields and `keep`
// stay).
void clear_state(VfEngine& e, std::span<const std::string_view> keep);

// For world.hash: a number for entities that have one, else the id; 0 for dead ones.
ecs::EntityNames entity_names(VfEngine& e);

} // namespace vf
