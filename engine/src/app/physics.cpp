#include "app/physics.h"

#include "app/engine.h"
#include "physics/body.h"

#include <algorithm>
#include <cmath>

namespace vf {

VfResult body_system(VfSystemCtx* ctx, const VfIter* it, void*) {
    const VoxelRuntime& v = ctx->engine->voxels;
    physics::Cells cells(v.world, v.registry, v.blocks.collision());
    auto* t = static_cast<VfTransform*>(it->columns[0]);
    auto* velocity = static_cast<VfVelocity*>(it->columns[1]);
    auto* bodies = static_cast<VfBody*>(it->columns[2]);
    for (u32 i = 0; i < it->count; ++i) {
        physics::Move m{t[i].pos, velocity[i].linear, bodies[i].flags, 0};
        physics::move_body(cells, bodies[i], it->dt, &m);
        t[i].pos = m.pos;
        t[i].rot.y = std::fmod(t[i].rot.y + velocity[i].turn * it->dt, 360.0f);
        velocity[i].linear = m.vel;
        bodies[i].flags = m.flags;
        bodies[i].landed = m.landed;
    }
    return VF_OK;
}

bool cast_ray(const VfEngine& e, const VfRayQuery& q, VfRayHit* hit) {
    *hit = {};
    hit->face = 6;
    f64 max = static_cast<f64>(q.max);
    if ((q.flags & VF_RAY_BLOCKS) != 0) {
        const VoxelRuntime& v = e.voxels;
        physics::Cells cells(v.world, v.registry, v.blocks.collision());
        physics::RayHit h;
        if (physics::cast_blocks(cells, q.origin, q.dir, max, &h)) {
            hit->kind = VF_RAY_HIT_BLOCK;
            hit->voxel = {h.voxel.x, h.voxel.y, h.voxel.z};
            hit->state = h.state;
            hit->face = h.face;
            hit->distance = static_cast<f32>(h.distance);
            max = h.distance;
        }
    }
    if ((q.flags & VF_RAY_ENTITIES) != 0) {
        const f64 o[3] = {q.origin.x, q.origin.y, q.origin.z};
        f64 d[3] = {static_cast<f64>(q.dir.x), static_cast<f64>(q.dir.y), static_cast<f64>(q.dir.z)};
        const f64 len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const f64 margin = static_cast<f64>(e.entities.index.largest());
        f64 lo[3], hi[3];
        for (u32 a = 0; a < 3; ++a) {
            d[a] /= len;
            lo[a] = std::min(o[a], o[a] + d[a] * max) - margin;
            hi[a] = std::max(o[a], o[a] + d[a] * max) + margin;
        }
        e.entities.index.each_in(lo, hi, [&](const entity::SpatialIndex::Item& it) {
            if (it.width <= 0 || it.entity == q.ignore) {
                return;
            }
            const f64 r = static_cast<f64>(it.width) * 0.5;
            const f64 l[3] = {it.pos.x - r, it.pos.y, it.pos.z - r};
            const f64 h[3] = {it.pos.x + r, it.pos.y + static_cast<f64>(it.height), it.pos.z + r};
            f64 at = 0;
            u32 face = 6;
            if (!physics::cast_box(o, d, l, h, max, &at, &face) ||
                (at == max && (hit->kind != VF_RAY_HIT_ENTITY || it.entity > hit->entity)) ||
                !e.world.alive(it.entity)) {
                return;
            }
            max = at;
            *hit = {};
            hit->kind = VF_RAY_HIT_ENTITY;
            hit->entity = it.entity;
            hit->face = face;
            hit->distance = static_cast<f32>(at);
        });
    }
    return hit->kind != VF_RAY_HIT_NONE;
}

VfVec3 look_direction(f32 yaw, f32 pitch) {
    constexpr f32 kRadians = 3.14159265f / 180.0f;
    const f32 y = yaw * kRadians, p = pitch * kRadians;
    return {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
}

} // namespace vf
