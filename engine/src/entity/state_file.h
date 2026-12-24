#pragma once

#include "core/types.h"
#include "entity/sleep.h"

#include <string>
#include <string_view>
#include <vector>

namespace vf::world {
class VoxelRegistry;
}

// What a save holds besides voxels (docs/architecture/08-persistence-content.md, ADR-076): entities with
// core:persistent, awake and asleep, and the resources of the game. The file describes its own types:
// fields are found by name, so structs may change between save and load. Ids of the running engine
// never reach the disk: entities are numbers, strings and voxel states are text.
//
//   u32 magic "VFST", u32 version; the rest is one zstd frame with a checksum:
//   texts; types (name, fields: name, type, array length); u64 next number;
//   resources and awake entities (number, values), sleepers by chunk (key, entities); since version 2 every
//   entity has u64 since (StoredEntity) after its number
//   Values are packed field by field, without padding.
namespace vf::entity {

constexpr u32 kStateVersion = 2; // 1 is read, too

struct WorldState {
    StoredTypes types;
    StoredEntity resources;          // one value each; references to entities are numbers, too
    std::vector<StoredEntity> awake; // by number
    std::vector<std::pair<u64, StoredChunk>> asleep; // by chunk key
    u64 next_number = 1;
};

// Any thread. `registry` turns voxel states into names.
std::string encode_state(const WorldState& state, const world::VoxelRegistry& registry);
// Voxel states that are not loaded become air and are listed in `missing`.
[[nodiscard]] bool decode_state(std::string_view data, const world::VoxelRegistry& registry, WorldState* out,
                                std::vector<std::string>* missing, std::string* error);

} // namespace vf::entity
