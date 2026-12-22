#pragma once

#include "app/stand.h"
#include "blocks/world_blocks.h"
#include "world/voxel_content.h"
#include "world/voxel_world.h"

namespace vf {

// The blocks of the stand in a voxel world of their own, with the types and pictures that family.bake
// would write (ADR-054). See sync_stand_game in app/stand.h.
struct StandGame {
    world::VoxelRegistry registry;
    world::ChannelRegistry channels;
    world::VoxelWorld world{channels};
    blocks::WorldBlocks blocks;
    model::ImageFiles images;
    bool ok = false;
    u64 revision = 0; // of the library
    u32 epoch = 0;
    IVec3 size{};
    std::vector<u16> shown; // block ids by cell
    world::VoxelState missing = 0;
};

} // namespace vf
