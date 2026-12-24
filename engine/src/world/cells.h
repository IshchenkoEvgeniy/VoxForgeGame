#pragma once

#include "core/types.h"
#include "world/collision.h"
#include "world/voxel_world.h"

namespace vf::world {

// Voxel states around a body or along a way. Remembers the chunk it read last. Use within one call: it holds
// pointers.
class Cells {
  public:
    Cells(const VoxelWorld& w, const VoxelRegistry& registry, const CollisionShapes& shapes)
        : m_world(&w), m_registry(&registry), m_shapes(&shapes) {}

    // False: the cell belongs to a chunk that is not loaded. Outside of the world is air.
    bool state(IVec3 p, u32* out);
    const CollisionShapes& shapes() const { return *m_shapes; }
    u8 flags(u32 state) const { return m_registry->flags(static_cast<VoxelState>(state)); }

  private:
    const VoxelWorld* m_world;
    const VoxelRegistry* m_registry;
    const CollisionShapes* m_shapes;
    const Chunk* m_chunk = nullptr;
    IVec3 m_at{};
    bool m_known = false, m_in_world = false;
};

} // namespace vf::world
