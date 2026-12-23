#include "physics/body.h"

#include "voxel/volume.h"

#include <algorithm>
#include <cmath>

namespace vf::physics {
namespace {

constexpr f64 kEps = 1e-7;    // touching is not overlapping
constexpr f64 kMaxMove = 8.0; // metres per tick and axis
constexpr f64 kLimit = static_cast<f64>(voxel::kCoordLimit - 64);

struct Box {
    f64 lo[3], hi[3];
};

Box box_at(const f64 pos[3], const VfBody& b) {
    const f64 r = static_cast<f64>(b.width) * 0.5;
    return {{pos[0] - r, pos[1], pos[2] - r}, {pos[0] + r, pos[1] + static_cast<f64>(b.height), pos[2] + r}};
}

i32 cell(f64 v) {
    return static_cast<i32>(std::floor(v));
}

// Calls fn(lo, hi) for each solid box whose cell can reach into `region`.
template <class F> void each_solid(Cells& cells, const Box& region, F&& fn) {
    const IVec3 lo{cell(region.lo[0]), cell(region.lo[1]) - 1, cell(region.lo[2])}; // boxes are up to 2 high
    const IVec3 hi{cell(region.hi[0]), cell(region.hi[1]), cell(region.hi[2])};
    constexpr world::ShapeBox kFull{{0, 0, 0}, {1, 1, 1}};
    for (i32 y = lo.y; y <= hi.y; ++y) {
        for (i32 z = lo.z; z <= hi.z; ++z) {
            for (i32 x = lo.x; x <= hi.x; ++x) {
                u32 s = 0;
                const std::span<const world::ShapeBox> boxes =
                    cells.state({x, y, z}, &s) ? cells.shapes().solid(s) : std::span(&kFull, 1);
                const f64 at[3] = {static_cast<f64>(x), static_cast<f64>(y), static_cast<f64>(z)};
                for (const world::ShapeBox& b : boxes) {
                    f64 l[3], h[3];
                    for (u32 a = 0; a < 3; ++a) {
                        l[a] = at[a] + static_cast<f64>(b.lo[a]);
                        h[a] = at[a] + static_cast<f64>(b.hi[a]);
                    }
                    fn(l, h);
                }
            }
        }
    }
}

// Moves along one axis up to the first obstacle; returns the way made. What the body already stands
// in does not hold it: whoever got a block or a door into himself can walk out.
f64 sweep(Cells& cells, const VfBody& body, f64 pos[3], u32 axis, f64 way) {
    if (way == 0) {
        return 0;
    }
    const Box b = box_at(pos, body);
    Box region = b;
    (way > 0 ? region.hi[axis] : region.lo[axis]) += way;
    const u32 u = (axis + 1) % 3, v = (axis + 2) % 3;
    f64 left = way;
    each_solid(cells, region, [&](const f64 lo[3], const f64 hi[3]) {
        if (hi[u] <= b.lo[u] + kEps || lo[u] >= b.hi[u] - kEps || hi[v] <= b.lo[v] + kEps ||
            lo[v] >= b.hi[v] - kEps) {
            return;
        }
        const f64 gap = way > 0 ? lo[axis] - b.hi[axis] : b.lo[axis] - hi[axis];
        if (gap > -kEps) {
            const f64 g = std::max(gap, 0.0);
            left = way > 0 ? std::min(left, g) : std::max(left, -g);
        }
    });
    pos[axis] += left;
    return left;
}

bool blocked(f64 made, f64 way) {
    return std::abs(made - way) > kEps;
}

// The part of `way` along one axis after which something is still under the feet, a step down at most.
f64 to_edge(Cells& cells, const VfBody& body, const f64 pos[3], u32 axis, f64 way) {
    const f64 reach = -(static_cast<f64>(body.step) + 0.01);
    const auto stands = [&](f64 part) {
        f64 p[3] = {pos[0], pos[1], pos[2]};
        p[axis] += way * part;
        return blocked(sweep(cells, body, p, 1, reach), reach);
    };
    if (way == 0 || stands(1) || !stands(0)) {
        return way;
    }
    f64 good = 0, bad = 1;
    for (int i = 0; i < 10; ++i) {
        const f64 mid = (good + bad) * 0.5;
        (stands(mid) ? good : bad) = mid;
    }
    return way * good;
}

} // namespace

bool Cells::state(IVec3 p, u32* out) {
    const IVec3 c = world::VoxelWorld::chunk_of(p);
    if (!m_known || !(c == m_at)) {
        m_known = true;
        m_at = c;
        m_in_world = m_world->chunk_in_world(c);
        m_chunk = m_in_world ? m_world->resolve(m_world->find_chunk(c)) : nullptr;
    }
    if (!m_chunk) {
        *out = 0;
        return !m_in_world;
    }
    *out = m_chunk->get(m_world->channels(), world::kBlocks,
                        voxel::local_index(static_cast<u32>(p.x & voxel::kBrickMask),
                                           static_cast<u32>(p.y & voxel::kBrickMask),
                                           static_cast<u32>(p.z & voxel::kBrickMask)));
    return true;
}

void move_body(Cells& cells, const VfBody& body, f32 dt, Move* m) {
    f64 pos[3] = {m->pos.x, m->pos.y, m->pos.z};
    f64 vel[3] = {static_cast<f64>(m->vel.x), static_cast<f64>(m->vel.y), static_cast<f64>(m->vel.z)};
    const u32 before = m->flags;
    m->flags = before & VF_BODY_CAREFUL;
    m->landed = 0;
    u32 s = 0;
    for (u32 a = 0; a < 3; ++a) {
        if (!(std::abs(pos[a]) < kLimit) || !std::isfinite(vel[a])) {
            m->vel = {};
            return; // out of the world: nothing to meet
        }
    }
    if (!cells.state({cell(pos[0]), cell(pos[1]), cell(pos[2])}, &s)) {
        m->flags |= VF_BODY_WAITING; // the ground is not there yet
        return;
    }
    const f64 h = static_cast<f64>(body.height), t = static_cast<f64>(dt);
    for (i32 y = cell(pos[1]); y <= cell(pos[1] + h * 0.5); ++y) {
        if (cells.state({cell(pos[0]), y, cell(pos[2])}, &s)) {
            const u8 f = cells.flags(s);
            m->flags |= (f & world::kVoxelClimbable) != 0 && body.climb > 0 ? VF_BODY_CLIMB : 0u;
            m->flags |= (f & world::kVoxelFluid) != 0 ? VF_BODY_FLUID : 0u;
        }
    }

    // The way under gravity is exact, so a jump is as high at 20 ticks per second as at 60.
    f64 fall = vel[1];
    if ((m->flags & VF_BODY_CLIMB) != 0) {
        vel[1] = std::max(vel[1], -static_cast<f64>(body.climb));
        fall = vel[1];
    } else {
        vel[1] -= static_cast<f64>(body.gravity) * t;
        fall = (fall + vel[1]) * 0.5;
    }
    const auto limit = [](f64 v) { return std::clamp(v, -kMaxMove, kMaxMove); };
    f64 way[3] = {limit(vel[0] * t), limit(fall * t), limit(vel[2] * t)};

    const f64 made_y = sweep(cells, body, pos, 1, way[1]);
    if (blocked(made_y, way[1])) {
        if (way[1] < 0) {
            m->flags |= VF_BODY_GROUND;
            m->landed = (before & VF_BODY_GROUND) == 0 ? static_cast<f32>(-vel[1]) : 0.0f;
        } else {
            m->flags |= VF_BODY_CEILING;
        }
        vel[1] = 0;
    }

    const u32 first = std::abs(way[0]) >= std::abs(way[2]) ? 0u : 2u, second = 2 - first;
    if ((before & VF_BODY_CAREFUL) != 0 && (m->flags & VF_BODY_GROUND) != 0) {
        f64 p[3] = {pos[0], pos[1], pos[2]};
        for (const u32 a : {first, second}) {
            const f64 kept = to_edge(cells, body, p, a, way[a]);
            if (kept != way[a]) {
                way[a] = kept;
                vel[a] = 0;
            }
            p[a] += way[a];
        }
    }
    const f64 start[3] = {pos[0], pos[1], pos[2]};
    f64 made[3] = {};
    made[first] = sweep(cells, body, pos, first, way[first]);
    made[second] = sweep(cells, body, pos, second, way[second]);
    const f64 step = static_cast<f64>(body.step);
    const bool grounded = (m->flags & VF_BODY_GROUND) != 0 || ((before & VF_BODY_GROUND) != 0 && way[1] <= 0);
    if ((blocked(made[0], way[0]) || blocked(made[2], way[2])) && grounded && step > 0) {
        // The same way from higher up: taken if it leads further and onto something.
        f64 up[3] = {start[0], start[1], start[2]}, over[3] = {};
        const f64 risen = sweep(cells, body, up, 1, step);
        over[first] = sweep(cells, body, up, first, way[first]);
        over[second] = sweep(cells, body, up, second, way[second]);
        const f64 down = sweep(cells, body, up, 1, -risen);
        const auto length = [](const f64 w[3]) { return w[0] * w[0] + w[2] * w[2]; };
        if (length(over) > length(made) + kEps && blocked(down, -risen)) {
            std::copy(up, up + 3, pos);
            std::copy(over, over + 3, made);
            m->flags |= VF_BODY_GROUND;
            vel[1] = 0;
        }
    }
    // Down a step the body stays on the ground instead of flying off.
    if ((before & VF_BODY_GROUND) != 0 && (m->flags & (VF_BODY_GROUND | VF_BODY_CLIMB)) == 0 && way[1] <= 0 &&
        step > 0) {
        f64 low[3] = {pos[0], pos[1], pos[2]};
        const f64 down = sweep(cells, body, low, 1, -step);
        if (blocked(down, -step)) {
            pos[1] = low[1];
            m->flags |= VF_BODY_GROUND;
            m->landed = 0;
            vel[1] = 0;
        }
    }
    for (const u32 a : {0u, 2u}) {
        if (blocked(made[a], way[a])) {
            vel[a] = 0;
            m->flags |= VF_BODY_WALL;
        }
    }
    m->pos = {pos[0], pos[1], pos[2]};
    m->vel = {static_cast<f32>(vel[0]), static_cast<f32>(vel[1]), static_cast<f32>(vel[2])};
}

bool overlaps(Cells& cells, const VfDVec3& pos, f32 width, f32 height) {
    VfBody body{};
    body.width = width;
    body.height = height;
    const f64 p[3] = {pos.x, pos.y, pos.z};
    const Box b = box_at(p, body);
    bool hit = false;
    each_solid(cells, b, [&](const f64 lo[3], const f64 hi[3]) {
        bool in = true;
        for (u32 a = 0; a < 3; ++a) {
            in = in && hi[a] > b.lo[a] + kEps && lo[a] < b.hi[a] - kEps;
        }
        hit = hit || in;
    });
    return hit;
}

bool cast_box(const f64 origin[3], const f64 dir[3], const f64 lo[3], const f64 hi[3], f64 max, f64* distance,
              u32* face) {
    f64 enter = 0, leave = max;
    u32 side = 6;
    for (u32 a = 0; a < 3; ++a) {
        if (dir[a] == 0) {
            if (origin[a] < lo[a] || origin[a] > hi[a]) {
                return false;
            }
            continue;
        }
        const f64 near = ((dir[a] > 0 ? lo[a] : hi[a]) - origin[a]) / dir[a];
        const f64 far = ((dir[a] > 0 ? hi[a] : lo[a]) - origin[a]) / dir[a];
        if (near > enter) {
            enter = near;
            side = a * 2 + (dir[a] > 0 ? 1 : 0);
        }
        leave = std::min(leave, far);
    }
    if (enter > leave) {
        return false;
    }
    *distance = enter;
    *face = side;
    return true;
}

bool cast_blocks(Cells& cells, const VfDVec3& origin, const VfVec3& direction, f64 max, RayHit* hit) {
    const f64 o[3] = {origin.x, origin.y, origin.z};
    f64 d[3] = {static_cast<f64>(direction.x), static_cast<f64>(direction.y), static_cast<f64>(direction.z)};
    const f64 len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(len > 0)) {
        return false;
    }
    i32 p[3];
    f64 next[3], step[3];
    for (u32 a = 0; a < 3; ++a) {
        d[a] /= len;
        p[a] = cell(o[a]);
        step[a] = d[a] != 0 ? 1.0 / std::abs(d[a]) : 1e30;
        const f64 edge = static_cast<f64>(p[a] + (d[a] > 0 ? 1 : 0));
        next[a] = d[a] != 0 ? (edge - o[a]) / d[a] : 1e30;
    }
    for (;;) {
        u32 s = 0;
        if (cells.state({p[0], p[1], p[2]}, &s) && s != 0) {
            bool found = false;
            f64 best = max;
            for (const world::ShapeBox& b : cells.shapes().outline(s)) {
                f64 lo[3], hi[3], at = 0;
                u32 face = 6;
                for (u32 a = 0; a < 3; ++a) {
                    lo[a] = static_cast<f64>(p[a]) + static_cast<f64>(b.lo[a]);
                    hi[a] = static_cast<f64>(p[a]) + static_cast<f64>(b.hi[a]);
                }
                if (cast_box(o, d, lo, hi, max, &at, &face) && (!found || at < best)) {
                    found = true;
                    best = at;
                    *hit = {{p[0], p[1], p[2]}, s, face, at};
                }
            }
            if (found) {
                return true;
            }
        }
        const u32 a = next[0] <= next[1] && next[0] <= next[2] ? 0u : next[1] <= next[2] ? 1u : 2u;
        if (next[a] > max) {
            return false;
        }
        next[a] += step[a];
        p[a] += d[a] > 0 ? 1 : -1;
    }
}

} // namespace vf::physics
