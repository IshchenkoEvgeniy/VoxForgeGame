#include "world/collision.h"

#include <algorithm>

namespace vf::world {
namespace {

constexpr f32 kMaxHeight = 2.0f; // a box reaches at most one cell above its own
constexpr f32 kDetail = 0.25f;   // smaller in every direction: a handle, no obstacle
constexpr f32 kThinnest = 1e-4f; // flat drawings (plants) have no volume

bool clip(ShapeBox* b, f32 top) {
    for (u32 a = 0; a < 3; ++a) {
        b->lo[a] = std::max(b->lo[a], 0.0f);
        b->hi[a] = std::min(b->hi[a], a == 1 ? top : 1.0f);
        if (b->hi[a] - b->lo[a] < kThinnest) {
            return false;
        }
    }
    return true;
}

} // namespace

void CollisionShapes::build(const VoxelRegistry& registry) {
    m_boxes = {ShapeBox{{0, 0, 0}, {1, 1, 1}}};
    m_solid.assign(registry.state_count(), {});
    m_outline.assign(registry.state_count(), {});
    for (u32 s = 1; s < registry.state_count(); ++s) {
        const u8 flags = registry.flags(static_cast<VoxelState>(s));
        m_solid[s].count = (flags & kVoxelSolid) != 0 && (flags & kVoxelFluid) == 0 ? 1 : 0;
        m_outline[s].count = (flags & kVoxelFluid) == 0 ? 1 : 0;
    }
}

void CollisionShapes::set_model(u32 state, u8 flags, std::span<const ShapeBox> boxes, f32 height) {
    if ((flags & kVoxelFluid) != 0) {
        return;
    }
    const auto detail = [](const ShapeBox& b) {
        return b.hi[0] - b.lo[0] < kDetail && b.hi[1] - b.lo[1] < kDetail && b.hi[2] - b.lo[2] < kDetail;
    };
    const auto add = [&](Range* r, f32 fixed, f32 top, bool all) {
        r->first = static_cast<u32>(m_boxes.size());
        for (ShapeBox b : boxes) {
            if (!all && detail(b)) {
                continue;
            }
            if (fixed > 0) {
                b.lo[1] = 0;
                b.hi[1] = fixed;
            }
            if (clip(&b, top)) {
                m_boxes.push_back(b);
            }
        }
        r->count = static_cast<u32>(m_boxes.size()) - r->first;
    };
    add(&m_outline[state], 0, 1.0f, true);
    if (m_outline[state].count == 0 && !boxes.empty()) {
        m_outline[state] = {0, 1}; // a flat drawing can still be aimed at
    }
    m_solid[state] = {};
    if ((flags & kVoxelSolid) == 0) {
        return;
    }
    add(&m_solid[state], height, height > 0 ? kMaxHeight : 1.0f, false);
}

} // namespace vf::world
