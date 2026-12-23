#pragma once

#include "core/types.h"
#include "world/voxel_content.h"

#include <utility>
#include <vector>

// The land far beyond the loaded chunks, as worldgen gives it and render draws it
// (docs/architecture/05-rendering.md, "Даль"; ADR-068).
namespace vf::world {

// What the woods of a biome look like together: crowns by their share of the area, the shares sum up to 1.
struct FarWood {
    std::vector<std::pair<f32, VoxelState>> crowns;
};

struct FarCell {             // a square of the ground, `step` voxels wide, seen at its middle
    i32 ground = 0;          // the first open voxel
    u16 tall = 0;            // voxels of a closed roof of crowns above the ground, 0: none
    u16 cover = 0;           // how much of the cell crowns hide, 0..255
    VoxelState state = kAir; // of the ground
    VoxelState crown = kAir; // one of the crowns, if cover > 0
    const FarWood* wood = nullptr;
};

// A tree or a boulder made simple: faces in voxels from the spot it stands on.
struct FarQuad {
    i8 x, y, z; // the corner with the lowest coordinates
    u8 face;    // +X -X +Y -Y +Z -Z
    u8 a, b;    // size: along Y and Z, X and Z, X and Y for faces along X, Y, Z
    VoxelState state;
};
struct FarTree {
    i32 x, y, z;
    const std::vector<FarQuad>* shape;
};

} // namespace vf::world
