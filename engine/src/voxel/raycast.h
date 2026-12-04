#pragma once

#include "core/math.h"
#include "core/types.h"

// Voxel ray casting (Amanatides–Woo DDA): picking in the editor viewport (view.pick, chapter 11)
// and later block picking in the world. Floats here only aim the ray: the hit is a voxel.
namespace vf::voxel {

class Volume;

struct RayHit {
    IVec3 voxel{};  // the first non-empty voxel on the ray
    IVec3 normal{}; // the face it was entered through (0,0,0 if the ray starts inside it)
    f32 t = 0;      // distance along the (normalised) direction to the entry point
    u16 value = 0;
};

// Casts a ray from `origin` along `dir` (need not be unit) up to `max_t`. Voxel v occupies
// [v, v + 1) on each axis. With `clip`, voxels outside it are skipped (as if empty).
bool raycast(const Volume& volume, const f32 origin[3], const f32 dir[3], f32 max_t, const IBox* clip,
             RayHit* hit);

} // namespace vf::voxel
