#include "world/cells.h"

#include "voxel/volume.h"

namespace vf::world {

bool Cells::state(IVec3 p, u32* out) {
    const IVec3 c = VoxelWorld::chunk_of(p);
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
    *out = m_chunk->get(m_world->channels(), kBlocks,
                        voxel::local_index(static_cast<u32>(p.x & voxel::kBrickMask),
                                           static_cast<u32>(p.y & voxel::kBrickMask),
                                           static_cast<u32>(p.z & voxel::kBrickMask)));
    return true;
}

} // namespace vf::world
