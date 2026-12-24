#include "nav/path.h"

#include "voxel/volume.h"

#include <algorithm>
#include <cmath>

namespace vf::nav {
namespace {

constexpr f64 kEps = 1e-4; // touching is not overlapping
constexpr f32 kDiagonal = 1.41421356f;

i32 cell_of(f64 v) {
    return static_cast<i32>(std::floor(v));
}

// Something solid is in the box. What is not loaded is solid.
bool blocked(world::Cells& cells, const f64 lo[3], const f64 hi[3]) {
    const i32 x0 = cell_of(lo[0] + kEps), x1 = cell_of(hi[0] - kEps);
    const i32 z0 = cell_of(lo[2] + kEps), z1 = cell_of(hi[2] - kEps);
    const i32 y0 = cell_of(lo[1] + kEps) - 1, y1 = cell_of(hi[1] - kEps); // boxes are up to 2 high
    for (i32 y = y0; y <= y1; ++y) {
        for (i32 z = z0; z <= z1; ++z) {
            for (i32 x = x0; x <= x1; ++x) {
                u32 s = 0;
                if (!cells.state({x, y, z}, &s)) {
                    if (y > y0) {
                        return true;
                    }
                    continue;
                }
                for (const world::ShapeBox& b : cells.shapes().solid(s)) {
                    const auto in = [&](u32 a, i32 at) {
                        return at + static_cast<f64>(b.hi[a]) > lo[a] + kEps &&
                               at + static_cast<f64>(b.lo[a]) < hi[a] - kEps;
                    };
                    if (in(0, x) && in(1, y) && in(2, z)) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// The body with its feet at height `y`, anywhere on the way between the middles of two columns.
bool way_blocked(world::Cells& cells, const Walker& w, IVec3 a, IVec3 b, f64 y, f64 top) {
    const f64 r = static_cast<f64>(w.width) * 0.5;
    const f64 lo[3] = {std::min(a.x, b.x) + 0.5 - r, y, std::min(a.z, b.z) + 0.5 - r};
    const f64 hi[3] = {std::max(a.x, b.x) + 0.5 + r, top, std::max(a.z, b.z) + 0.5 + r};
    return blocked(cells, lo, hi);
}

bool has_flag(world::Cells& cells, IVec3 p, u8 flag) {
    u32 s = 0;
    return cells.state(p, &s) && (cells.flags(s) & flag) != 0;
}

bool at_ladder(world::Cells& cells, const Walker& w, IVec3 p) {
    return w.climb && has_flag(cells, p, world::kVoxelClimbable);
}

f64 feet(const Point& p) {
    return static_cast<f64>(p.cell.y) + static_cast<f64>(p.floor);
}

} // namespace

bool stand(world::Cells& cells, const Walker& w, IVec3 c, f32* floor) {
    if (has_flag(cells, c, world::kVoxelFluid)) {
        return false;
    }
    const f64 r = static_cast<f64>(w.width) * 0.5, h = static_cast<f64>(w.height);
    const f64 x = c.x + 0.5, z = c.z + 0.5;
    f32 tops[8];
    u32 n = 0;
    for (i32 y = c.y - 1; y <= c.y; ++y) {
        for (i32 cz = cell_of(z - r + kEps); cz <= cell_of(z + r - kEps); ++cz) {
            for (i32 cx = cell_of(x - r + kEps); cx <= cell_of(x + r - kEps); ++cx) {
                u32 s = 0;
                if (!cells.state({cx, y, cz}, &s)) {
                    return false;
                }
                for (const world::ShapeBox& b : cells.shapes().solid(s)) {
                    const f32 top = static_cast<f32>(y - c.y) + b.hi[1];
                    const bool under = cx + static_cast<f64>(b.hi[0]) > x - r + kEps &&
                                       cx + static_cast<f64>(b.lo[0]) < x + r - kEps &&
                                       cz + static_cast<f64>(b.hi[2]) > z - r + kEps &&
                                       cz + static_cast<f64>(b.lo[2]) < z + r - kEps;
                    if (under && top > -1e-4f && top < 1 - 1e-4f && n < std::size(tops) &&
                        std::find(tops, tops + n, top) == tops + n) {
                        tops[n++] = top;
                    }
                }
            }
        }
    }
    std::sort(tops, tops + n);
    if (n == 0 && at_ladder(cells, w, c)) {
        tops[n++] = 0;
    }
    for (u32 i = 0; i < n; ++i) {
        const f64 y = c.y + std::max(0.0, static_cast<f64>(tops[i]));
        const f64 lo[3] = {x - r, y, z - r}, hi[3] = {x + r, y + h, z + r};
        if (!blocked(cells, lo, hi)) {
            *floor = std::max(0.0f, tops[i]);
            return true;
        }
    }
    return false;
}

bool step_to(world::Cells& cells, const Walker& w, const Point& a, i32 dx, i32 dy, i32 dz, Point* b,
             f32* cost) {
    const f64 from = feet(a), h = static_cast<f64>(w.height);
    if (dy != 0) { // along a ladder
        const IVec3 to{a.cell.x, a.cell.y + dy, a.cell.z};
        if (!at_ladder(cells, w, dy > 0 ? a.cell : to) || !stand(cells, w, to, &b->floor)) {
            return false;
        }
        b->cell = to;
        b->kind = Kind::Climb;
        *cost = 1.3f;
        return !way_blocked(cells, w, a.cell, to, std::min(from, feet(*b)), std::max(from, feet(*b)) + h);
    }
    const IVec3 side{a.cell.x + dx, a.cell.y, a.cell.z + dz};
    const bool diagonal = dx != 0 && dz != 0;
    const f64 step = static_cast<f64>(w.step) + 1e-3;
    const bool ladder = at_ladder(cells, w, a.cell);
    // Highest first: what is found lies open to the sky as far as this step needs it.
    const i32 lowest = diagonal ? -1 : -static_cast<i32>(std::ceil(w.drop));
    for (i32 y = 1; y >= lowest; --y) {
        const IVec3 to{side.x, side.y + y, side.z};
        if (y < 0 && has_flag(cells, {to.x, to.y, to.z}, world::kVoxelFluid)) {
            return false;
        }
        if (!stand(cells, w, to, &b->floor)) {
            continue;
        }
        b->cell = to;
        const f64 rise = feet(*b) - from;
        if (rise > step) {
            const bool up = ladder && rise <= 1 + 1e-3; // off the end of a ladder
            if (diagonal || (!up && rise > static_cast<f64>(w.jump) + 1e-3)) {
                continue; // perhaps there is a place below it: under a bridge
            }
            b->kind = up ? Kind::Climb : Kind::Jump;
            *cost = 1.6f;
        } else if (rise < -step) {
            if (diagonal || -rise > static_cast<f64>(w.drop) + 1e-3) {
                return false;
            }
            b->kind = Kind::Drop;
            *cost = 1 + 0.3f * static_cast<f32>(-rise);
        } else {
            b->kind = Kind::Walk;
            *cost = diagonal ? kDiagonal : 1.0f;
        }
        const f64 high = std::max(from, feet(*b));
        if (way_blocked(cells, w, a.cell, to, high, high + h) ||
            (rise > step && way_blocked(cells, w, a.cell, a.cell, from, high + h)) ||
            (rise < -step && way_blocked(cells, w, to, to, feet(*b), high + h))) {
            continue;
        }
        return true;
    }
    return false;
}

bool still_open(world::Cells& cells, const Walker& w, const Point& a, const Point& b) {
    const i32 dx = b.cell.x - a.cell.x, dz = b.cell.z - a.cell.z;
    Point now;
    f32 cost = 0;
    return step_to(cells, w, a, dx, dx == 0 && dz == 0 ? b.cell.y - a.cell.y : 0, dz, &now, &cost) &&
           now.cell == b.cell && now.kind == b.kind;
}

bool reached(const VfDVec3& at, const VfDVec3& goal, f32 near) {
    return std::hypot(at.x - goal.x, at.z - goal.z) <= static_cast<f64>(near) &&
           std::abs(at.y - goal.y) <= static_cast<f64>(kReachUp);
}

void Search::start(const Walker& w, const VfDVec3& from, const VfDVec3& goal, f32 near) {
    m_walker = w;
    m_from = from;
    m_goal = goal;
    m_near = std::max(near, 0.71f); // the middle of a cell is that far from its corner
    m_begun = false;
    m_closed = 0;
    m_nodes.clear();
    m_open.clear();
    m_path.clear();
    m_table.assign(1024, 0);
}

f32 Search::left_from(const Point& p) const { // never more than the way costs
    const VfDVec3 at = p.pos();
    const f32 x = static_cast<f32>(std::abs(at.x - m_goal.x)),
              z = static_cast<f32>(std::abs(at.z - m_goal.z));
    return std::max(0.0f, std::max(x, z) + (kDiagonal - 1) * std::min(x, z) - m_near);
}

u32& Search::slot(IVec3 c) {
    const auto place = [&](const std::vector<u32>& table, IVec3 at) {
        u64 h = static_cast<u64>(static_cast<u32>(at.x)) * 0x9E3779B97F4A7C15ull ^
                static_cast<u64>(static_cast<u32>(at.y)) * 0xC2B2AE3D27D4EB4Full ^
                static_cast<u64>(static_cast<u32>(at.z)) * 0x165667B19E3779F9ull;
        h ^= h >> 29;
        usize i = static_cast<usize>(h) & (table.size() - 1);
        while (table[i] != 0 && !(m_nodes[table[i] - 1].at.cell == at)) {
            i = (i + 1) & (table.size() - 1);
        }
        return i;
    };
    if (m_nodes.size() * 2 >= m_table.size()) {
        std::vector<u32> larger(m_table.size() * 4, 0);
        for (u32 n = 0; n < m_nodes.size(); ++n) {
            larger[place(larger, m_nodes[n].at.cell)] = n + 1;
        }
        m_table.swap(larger);
    }
    return m_table[place(m_table, c)];
}

void Search::reach(const Point& p, f32 cost, u32 parent) {
    u32& s = slot(p.cell);
    if (s == 0) {
        s = static_cast<u32>(m_nodes.size()) + 1;
        m_nodes.push_back({p, cost, parent, false});
    } else {
        Node& n = m_nodes[s - 1];
        if (n.closed || cost >= n.cost) {
            return;
        }
        n = {p, cost, parent, false};
    }
    const f32 left = left_from(p);
    m_open.push_back({cost + left, left, s - 1});
    std::push_heap(m_open.begin(), m_open.end(), [](const Open& a, const Open& b) {
        return a.total != b.total ? a.total > b.total : a.left != b.left ? a.left > b.left : a.node > b.node;
    });
}

bool Search::begin(world::Cells& cells) {
    m_begun = true;
    constexpr f64 kFar = static_cast<f64>(voxel::kCoordLimit - 256);
    for (const f64 v : {m_from.x, m_from.y, m_from.z, m_goal.x, m_goal.y, m_goal.z}) {
        if (!(std::abs(v) < kFar)) {
            return false;
        }
    }
    // The cell of the feet, else the nearest one: a body can hang over an edge with its middle. In the
    // air: where it is going to land.
    const IVec3 at{cell_of(m_from.x), cell_of(m_from.y + 1e-3), cell_of(m_from.z)};
    for (i32 down = 0; down <= 4; ++down) {
        Point best;
        f64 nearest = 1e9;
        for (i32 dz = -1; dz <= 1; ++dz) {
            for (i32 dx = -1; dx <= 1; ++dx) {
                Point p;
                p.cell = {at.x + dx, at.y - down, at.z + dz};
                const f64 d = std::hypot(p.cell.x + 0.5 - m_from.x, p.cell.z + 0.5 - m_from.z);
                if (d < nearest && d < 0.5 + static_cast<f64>(m_walker.width) &&
                    stand(cells, m_walker, p.cell, &p.floor)) {
                    nearest = d;
                    best = p;
                }
            }
        }
        if (nearest < 1e9) {
            reach(best, 0, ~0u);
            m_best = 0;
            m_first_left = m_best_left =
                left_from(best) + static_cast<f32>(std::abs(best.pos().y - m_goal.y)) * 1.5f;
            return true;
        }
    }
    return false;
}

Found Search::finish(u32 node, Found f) {
    for (u32 n = node; m_nodes[n].parent != ~0u; n = m_nodes[n].parent) {
        m_path.push_back(m_nodes[n].at);
    }
    std::reverse(m_path.begin(), m_path.end());
    return f;
}

Found Search::run(world::Cells& cells, u32 budget) {
    if (!m_begun && !begin(cells)) {
        return Found::None;
    }
    const auto later = [](const Open& a, const Open& b) {
        return a.total != b.total ? a.total > b.total : a.left != b.left ? a.left > b.left : a.node > b.node;
    };
    while (budget > 0 && !m_open.empty() && m_closed < kMaxNodes) {
        std::pop_heap(m_open.begin(), m_open.end(), later);
        const u32 n = m_open.back().node;
        m_open.pop_back();
        if (m_nodes[n].closed) {
            continue; // an older, longer way to it
        }
        m_nodes[n].closed = true;
        ++m_closed;
        --budget;
        const Point at = m_nodes[n].at;
        const f32 cost = m_nodes[n].cost;
        if (reached(at.pos(), m_goal, m_near)) {
            return finish(n, Found::Path);
        }
        const f32 left = left_from(at) + static_cast<f32>(std::abs(at.pos().y - m_goal.y)) * 1.5f;
        if (left < m_best_left) {
            m_best_left = left;
            m_best = n;
        }
        Point to;
        f32 more = 0;
        constexpr i32 kAround[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
        for (const auto& d : kAround) {
            if (step_to(cells, m_walker, at, d[0], 0, d[1], &to, &more)) {
                reach(to, cost + more, n);
            }
        }
        for (const i32 dy : {1, -1}) {
            if (step_to(cells, m_walker, at, 0, dy, 0, &to, &more)) {
                reach(to, cost + more, n);
            }
        }
    }
    if (!m_open.empty() && m_closed < kMaxNodes) {
        return Found::Searching;
    }
    return m_best_left < m_first_left - 0.5f ? finish(m_best, Found::Nearest) : Found::None;
}

} // namespace vf::nav
