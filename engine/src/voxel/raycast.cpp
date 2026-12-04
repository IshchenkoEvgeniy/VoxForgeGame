#include "voxel/raycast.h"

#include "voxel/volume.h"

#include <cmath>
#include <limits>

namespace vf::voxel {
namespace {

IVec3 axis_vec(int axis, i32 s) {
    return {axis == 0 ? s : 0, axis == 1 ? s : 0, axis == 2 ? s : 0};
}

} // namespace

bool raycast(const Volume& volume, const f32 origin[3], const f32 dir_in[3], f32 max_t, const IBox* clip,
             RayHit* hit) {
    IBox bounds = volume.bounds();
    if (clip) {
        bounds = bounds.intersect(*clip);
    }
    const f32 len = std::sqrt(dir_in[0] * dir_in[0] + dir_in[1] * dir_in[1] + dir_in[2] * dir_in[2]);
    if (bounds.empty() || !(len > 0)) {
        return false;
    }
    const f32 dir[3] = {dir_in[0] / len, dir_in[1] / len, dir_in[2] / len};
    const i32 lo[3] = {bounds.min.x, bounds.min.y, bounds.min.z};
    const i32 hi[3] = {bounds.max.x, bounds.max.y, bounds.max.z};

    // Clip the ray to the bounds (slab test): only that segment can hit.
    f32 t0 = 0, t1 = max_t;
    for (int a = 0; a < 3; ++a) {
        const f32 bmin = static_cast<f32>(lo[a]), bmax = static_cast<f32>(hi[a]) + 1.0f;
        if (dir[a] == 0) {
            if (origin[a] < bmin || origin[a] >= bmax) {
                return false;
            }
            continue;
        }
        f32 ta = (bmin - origin[a]) / dir[a], tb = (bmax - origin[a]) / dir[a];
        if (ta > tb) {
            std::swap(ta, tb);
        }
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
    }
    if (t0 > t1) {
        return false;
    }

    // Start just inside the segment; the entry face is the axis that set t0.
    i32 cell[3], step[3];
    f32 t_max[3], t_delta[3];
    IVec3 normal{};
    for (int a = 0; a < 3; ++a) {
        const f32 p = origin[a] + dir[a] * t0;
        cell[a] = static_cast<i32>(std::floor(p));
        if (cell[a] < lo[a]) {
            cell[a] = lo[a];
        } else if (cell[a] > hi[a]) {
            cell[a] = hi[a];
        }
        if (dir[a] > 0) {
            step[a] = 1;
            t_delta[a] = 1.0f / dir[a];
            t_max[a] = (static_cast<f32>(cell[a] + 1) - origin[a]) / dir[a];
        } else if (dir[a] < 0) {
            step[a] = -1;
            t_delta[a] = -1.0f / dir[a];
            t_max[a] = (static_cast<f32>(cell[a]) - origin[a]) / dir[a];
        } else {
            step[a] = 0;
            t_delta[a] = t_max[a] = std::numeric_limits<f32>::infinity();
        }
    }
    if (t0 > 0) { // entered through a face of the bounds: which one?
        int axis = 0;
        f32 best = -std::numeric_limits<f32>::infinity();
        for (int a = 0; a < 3; ++a) {
            if (dir[a] == 0) {
                continue;
            }
            const f32 face = dir[a] > 0 ? static_cast<f32>(lo[a]) : static_cast<f32>(hi[a]) + 1.0f;
            const f32 t = (face - origin[a]) / dir[a];
            if (t > best) {
                best = t;
                axis = a;
            }
        }
        normal = axis_vec(axis, -step[axis]);
    }

    f32 t = t0;
    // At most one step per cell along the bounds' diagonal.
    const i64 max_steps = static_cast<i64>(hi[0] - lo[0]) + (hi[1] - lo[1]) + (hi[2] - lo[2]) + 3;
    for (i64 n = 0; n < max_steps; ++n) {
        if (cell[0] < lo[0] || cell[0] > hi[0] || cell[1] < lo[1] || cell[1] > hi[1] || cell[2] < lo[2] ||
            cell[2] > hi[2] || t > t1) {
            return false;
        }
        const IVec3 v{cell[0], cell[1], cell[2]};
        const u16 value = volume.get(v);
        if (value != 0) {
            hit->voxel = v;
            hit->normal = normal;
            hit->t = t;
            hit->value = value;
            return true;
        }
        int a = t_max[0] < t_max[1] ? (t_max[0] < t_max[2] ? 0 : 2) : (t_max[1] < t_max[2] ? 1 : 2);
        t = t_max[a];
        t_max[a] += t_delta[a];
        cell[a] += step[a];
        normal = axis_vec(a, -step[a]);
    }
    return false;
}

} // namespace vf::voxel
