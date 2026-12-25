#pragma once

#include "core/math.h"
#include "core/types.h"
#include "model/rig.h"
#include "render/buffer.h"
#include "render/model_meshes.h"

#include <span>
#include <string>
#include <vector>

namespace vf::jobs {
class Pool;
}

// Entities of the world on the GPU (docs/architecture/05-rendering.md, ADR-056): the bricks of all
// entity models lie in one buffer and are meshed once; per frame there is one instanced draw per brick,
// however many entities use it.
namespace vf::render {

class WorldMeshes;

struct EntityPart {    // a part of a model where the pose of one entity puts it
    u32 source = 0;    // index into EntityScene::sources
    IVec3 cell{};      // the voxel whose chunk lights it
    model::Affine to;  // model voxels -> metres relative to EntityScene::origin
    u32 palette = 0;   // its first colour in EntityScene::palette
    bool casts = true; // a shadow of the sun
    u32 tint = 0;      // 0xAARRGGBB over its colours, A: how much
    u32 layer = 0;     // of two parts with a face at the same place the one with the higher layer is seen
};
struct EntityShadow { // a square metre of the ground (shaders/entity.slang)
    f32 corner[3];    // relative to EntityScene::origin
    f32 strength;
    f32 uv[2]; // of the corner, 1 = edge of the round shadow
    f32 size;  // uv across the square
    f32 pad = 0;
};
static_assert(sizeof(EntityShadow) == 32);

struct EntityScene {
    IVec3 origin{};                // near the camera: floats stay exact
    std::vector<EntityPart> parts; // in any order
    std::vector<EntityShadow> shadows;
    std::span<const MeshSource> sources; // parts of all models, id = index + 1
    u32 revision = 0;                    // of the sources
    std::span<const u32> palette;        // RGBA8 and material (pack_material) per colour; grows at its end
    u32 palette_revision = 0;            // changes when older colours do
};

struct EntityStats {
    u32 parts = 0, draws = 0;
    u64 quads = 0;
};

class EntityMeshes {
  public:
    struct Pipelines {
        VkPipeline models = VK_NULL_HANDLE, shadows = VK_NULL_HANDLE;
    };
    void shutdown(const Gpu& gpu);
    // Fills the buffers of a frame slot. `all`: mesh everything now (pictures).
    void prepare(const Gpu& gpu, const EntityScene& scene, const WorldMeshes& world, IVec3 anchor, u32 slot,
                 bool all, jobs::Pool& pool, u64 frame, u64 completed);
    void draw(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages, const Pipelines& p,
              u64 world_frame, u32 slot) const;
    // Into a shadow map; `world_frame` has its projection.
    void draw_casters(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages, VkPipeline p,
                      u64 world_frame, u32 slot) const;
    const EntityStats& stats() const { return m_stats; }

  private:
    struct Draw {
        u32 vertices = 0, instances = 0, first = 0;
    };
    struct Slot {
        HostBuffer bricks, shadows, palette;
        u32 palette_revision = 0;
        usize palette_size = 0; // words that are there
    };
    bool upload_palette(const Gpu& gpu, const EntityScene& scene, Slot& s);
    ModelMeshes m_meshes;
    bool m_ready = false;
    u32 m_revision = 0;
    Slot m_slots[2]; // kFramesInFlight
    std::vector<Draw> m_draws;
    u32 m_shadow_count = 0;
    EntityStats m_stats;
    std::vector<u32> m_order, m_first; // parts by source
};

} // namespace vf::render
