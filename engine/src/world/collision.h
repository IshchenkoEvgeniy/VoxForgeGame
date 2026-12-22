#pragma once

#include "core/types.h"
#include "world/voxel_registry.h"

#include <span>
#include <vector>

// What voxel states are to bodies and to rays: boxes inside their cell (docs/architecture/06, "Физика").
// Filled when the content is loaded (blocks/world_blocks.cpp), fixed afterwards.
namespace vf::world {

struct ShapeBox { // blocks, relative to the cell
    f32 lo[3], hi[3];
};

class CollisionShapes {
  public:
    // Every state as its flags say: full cells for solid types; rays hit all but air and fluids.
    void build(const VoxelRegistry& registry);
    // The state has a model. `boxes`: its geometry; `height` > 0: bodies meet it as if every box went
    // from the ground up to there (a fence is 1.5 blocks high, so nobody jumps over it).
    // Details under 1/4 of a block in every direction (a door handle) hold nobody.
    void set_model(u32 state, u8 flags, std::span<const ShapeBox> boxes, f32 height);

    // Empty: nothing to collide with. Boxes stay within the cell sideways, and may reach up to y = 2.
    std::span<const ShapeBox> solid(u32 state) const { return range(m_solid, state); }
    std::span<const ShapeBox> outline(u32 state) const { return range(m_outline, state); } // for rays
    u32 state_count() const { return static_cast<u32>(m_solid.size()); }

  private:
    struct Range {
        u32 first = 0, count = 0;
    };
    std::span<const ShapeBox> range(const std::vector<Range>& r, u32 state) const {
        return state < r.size() ? std::span(m_boxes).subspan(r[state].first, r[state].count)
                                : std::span<const ShapeBox>();
    }
    std::vector<ShapeBox> m_boxes; // [0]: the full cell
    std::vector<Range> m_solid, m_outline;
};

} // namespace vf::world
