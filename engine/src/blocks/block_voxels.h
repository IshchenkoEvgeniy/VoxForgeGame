#pragma once

#include "model/image.h"
#include "model/model.h"

#include <map>
#include <string>

namespace vf::world {
class VoxelRegistry;
struct VoxelType;
} // namespace vf::world

namespace vf::blocks {
class WorldBlocks;

// A voxel type as a voxel model of 16 to a side: what lies on the ground, is held in a hand or drawn as an
// icon looks like the block in the world. The origin is in the middle of its bottom. `images` keeps what was
// read from disk, by path.
model::Model block_voxels(const world::VoxelType& type, const WorldBlocks& blocks,
                          std::map<std::string, model::Image>* images);

} // namespace vf::blocks
