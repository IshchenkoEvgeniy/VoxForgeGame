#pragma once

#include "core/types.h"
#include "mesh/mesher.h"

#include <vector>

namespace vf::world {
class VoxelRegistry;
}

// The surface of fluids (docs/architecture/05-rendering.md, "Вода"; ADR-079): it slopes from strong to weak
// streams, so it cannot be made of whole faces like cubes.
namespace vf::render {

struct FluidLook { // per state
    u8 fluid = 0;  // 0: none; the same number: one body of water
    u8 height = 0; // of the surface, sixteenths of a block; 15: the whole block
    bool source = false;
};
constexpr u8 kFluidSurface = 14, kFluidFull = 15;

std::vector<FluidLook> fluid_looks(const world::VoxelRegistry& registry);

// Appends the faces of the fluids in `voxels` (padded, see mesh::Scratch) and takes them out of it.
// `glass`: as for mesh_brick. A face as mesh::Quad, but with the heights of its four corners in the upper
// half of b: 4 bits each, x0z0, x1z0, x0z1, x1z1.
void mesh_fluids(u16* voxels, const std::vector<FluidLook>& looks, const u64* glass,
                 std::vector<mesh::Quad>* out);

} // namespace vf::render
