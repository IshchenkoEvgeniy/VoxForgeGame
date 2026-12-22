#pragma once

#include "core/types.h"
#include "model/model.h"
#include "model/tri_mesh.h"

#include <string>

// Triangle meshes -> voxels (phase 3 E3.3; ADR-048). Rays through the voxel centres along the three
// axes find where they enter and leave the mesh; a voxel is solid if most of the rays say that its
// centre is inside. Pieces thinner than a voxel are kept where a ray crosses them. A mesh that lies
// on the voxel grid (our own export) comes back exactly.
namespace vf::model {

// Auto: solid if the mesh is closed, otherwise the surface and whatever is clearly inside.
enum class VoxelFill : u8 { Auto, Solid, Surface };

struct VoxelizeDesc {
    // Either the size of a voxel in the units of the file (metres in glTF), which keeps the place of
    // the model on the grid, or the number of voxels along its longest side.
    f64 voxel_size = 0;
    i32 resolution = 64;
    VoxelFill fill = VoxelFill::Auto;
    bool split = true;   // a part per object of the file; otherwise one part
    u32 max_colors = 64; // of the whole model
};

constexpr i32 kMaxVoxelizeSide = 1024;

struct VoxelizeStats {
    u64 triangles = 0, voxels = 0;
    u32 open_objects = 0;  // objects with holes in their surface
    u32 empty_objects = 0; // too small to leave a voxel
};

bool voxelize(const TriMesh& mesh, const VoxelizeDesc& desc, Model* out, VoxelizeStats* stats,
              std::string* error);

} // namespace vf::model
