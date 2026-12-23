#pragma once

#include "core/types.h"
#include "world/voxel_content.h"

// The land far beyond the loaded chunks, as worldgen gives it and render draws it
// (docs/architecture/05-rendering.md, "Даль"; ADR-068).
namespace vf::world {

struct FarCell {             // a square of the ground, `step` voxels wide, seen at its middle
    i32 ground = 0;          // the first open voxel
    u16 tall = 0;            // voxels of crowns above the ground, 0: none that matter
    u16 cover = 0;           // how much of the cell crowns hide, 0..255
    VoxelState state = kAir; // of the ground
    VoxelState crown = kAir; // what crowns are made of, if cover > 0
};

} // namespace vf::world
