#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"
#include "world/cells.h"

#include <vector>

// Ways of upright bodies over blocks (docs/architecture/06, "Навигация"; ADR-078). Reads the real shapes of
// the blocks, the same ones that physics meets: a slab is a step, an open door is a way. Pure functions of
// the world and the arguments: any number of threads.
namespace vf::nav {

struct Walker {
    f32 width = 0.6f, height = 1.8f;
    f32 step = 0.6f; // walks up so high
    f32 jump = 1.1f; // jumps up so high; 0: does not jump
    f32 drop = 3.0f; // falls so deep of its own will
    bool climb = true;
};

enum class Kind : u8 { Walk, Jump, Drop, Climb }; // how one gets to a point

struct Point {
    IVec3 cell{};  // of the feet
    f32 floor = 0; // above the bottom of the cell, 0..1
    Kind kind = Kind::Walk;
    VfDVec3 pos() const { // the feet, in the middle of the cell
        return {cell.x + 0.5, static_cast<f64>(cell.y) + static_cast<f64>(floor), cell.z + 0.5};
    }
};

// The body can be in this cell: on a floor or at a ladder. Fluids are no place to stand.
bool stand(world::Cells& cells, const Walker& w, IVec3 cell, f32* floor);
// The step from `a` to the column at (dx, dz), or along a ladder with dy; false: there is none.
bool step_to(world::Cells& cells, const Walker& w, const Point& a, i32 dx, i32 dy, i32 dz, Point* b,
             f32* cost);
// The step a -> b, both of one path, is still there.
bool still_open(world::Cells& cells, const Walker& w, const Point& a, const Point& b);

constexpr f32 kReachUp = 1.25f; // a goal counts as reached from a floor that much above or below it
bool reached(const VfDVec3& at, const VfDVec3& goal, f32 near);

enum class Found : u8 {
    Searching,
    Path,
    Nearest, // the goal cannot be reached: the way to the closest place
    None
};

// A* that can stop and go on: the cost of one tick is counted in cells, never in time.
class Search {
  public:
    static constexpr u32 kMaxNodes = 12000; // of one search; roughly 60-100 metres of open country

    // Keeps its memory for the next search.
    void start(const Walker& w, const VfDVec3& from, const VfDVec3& goal, f32 near);
    // Looks at up to `budget` cells more.
    Found run(world::Cells& cells, u32 budget);
    const std::vector<Point>& path() const { return m_path; } // without the cell it starts in
    u32 looked_at() const { return m_closed; }

  private:
    struct Node {
        Point at;
        f32 cost = 0;
        u32 parent = ~0u;
        bool closed = false;
    };
    struct Open {
        f32 total, left;
        u32 node;
    };
    bool begin(world::Cells& cells);
    void reach(const Point& p, f32 cost, u32 parent);
    f32 left_from(const Point& p) const;
    u32& slot(IVec3 cell);
    Found finish(u32 node, Found f);

    Walker m_walker;
    VfDVec3 m_from{}, m_goal{};
    f32 m_near = 0;
    bool m_begun = false;
    u32 m_closed = 0, m_best = 0;
    f32 m_best_left = 0, m_first_left = 0;
    std::vector<Node> m_nodes;
    std::vector<Open> m_open; // a heap
    std::vector<u32> m_table; // node + 1 by cell, open addressing
    std::vector<Point> m_path;
};

} // namespace vf::nav
