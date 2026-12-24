#pragma once

#include "core/math.h"
#include "core/types.h"
#include "render/buffer.h"

#include <vector>

// Particles as squares that face the camera (docs/architecture/05-rendering.md, "Частицы"; ADR-080): one
// instanced draw for all of them. Solid pixels, so their order does not matter.
namespace vf::render {

class WorldMeshes;

struct ParticleSprite {
    f32 pos[3]; // of its middle, relative to ParticleScene::origin
    f32 size;
    u32 color; // RGBA8 sRGB; alpha: how many of its pixels are there
    u32 state; // of the block it is a piece of; 0: only the colour
    u32 piece; // which part of the picture
    bool glow;
};
struct ParticleScene {
    IVec3 origin{};
    std::vector<ParticleSprite> sprites;
};

class ParticleDraw {
  public:
    void shutdown(const Gpu& gpu);
    void prepare(const Gpu& gpu, const ParticleScene& scene, const WorldMeshes& world, IVec3 anchor,
                 u32 slot);
    u32 count() const { return m_count; }
    VkDeviceAddress data(u32 slot) const { return m_slots[slot].address; }

  private:
    HostBuffer m_slots[2]; // kFramesInFlight
    u32 m_count = 0;
};

} // namespace vf::render
