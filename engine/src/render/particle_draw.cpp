#include "render/particle_draw.h"

#include "core/log.h"
#include "render/world_meshes.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace vf::render {
namespace {

struct Sprite { // shaders/world.slang, Particle
    f32 pos[3];
    f32 size;
    u32 color, state, piece, light_value;
    u64 light;
    i32 chunk[3];
    u32 glow;
    u32 pad[2];
};
static_assert(sizeof(Sprite) == 64);

} // namespace

void ParticleDraw::shutdown(const Gpu& gpu) {
    for (HostBuffer& b : m_slots) {
        b.destroy(gpu);
    }
}

void ParticleDraw::prepare(const Gpu& gpu, const ParticleScene& scene, const WorldMeshes& world, IVec3 anchor,
                           u32 slot) {
    m_count = 0;
    HostBuffer& b = m_slots[slot];
    const usize bytes = scene.sprites.size() * sizeof(Sprite);
    if (bytes == 0) {
        return;
    }
    if (b.size < bytes) {
        b.destroy(gpu); // the slot's previous frame is done
        std::string error;
        if (!b.create(gpu, std::max<usize>(bytes * 2, 4096), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
            VF_WARN("render", "particles: {}", error);
            return;
        }
    }
    const IVec3 shift = scene.origin - anchor;
    auto* out = reinterpret_cast<Sprite*>(b.mapped);
    for (const ParticleSprite& p : scene.sprites) {
        Sprite s{};
        s.pos[0] = p.pos[0] + static_cast<f32>(shift.x);
        s.pos[1] = p.pos[1] + static_cast<f32>(shift.y);
        s.pos[2] = p.pos[2] + static_cast<f32>(shift.z);
        s.size = p.size;
        s.color = p.color;
        s.state = p.state;
        s.piece = p.piece;
        s.glow = p.glow ? 1 : 0;
        if (p.state != 0) { // for blocks without a picture of their own: models, plain colours
            s.color = (p.color & 0xFF000000u) | (world.color_of(p.state) & 0xFFFFFFu);
        }
        const auto chunk = [&](f32 v, i32 a) {
            return (static_cast<i32>(std::floor(v)) + a) >> voxel::kBrickShift;
        };
        const IVec3 c{chunk(s.pos[0], anchor.x), chunk(s.pos[1], anchor.y), chunk(s.pos[2], anchor.z)};
        world.light_of(c, &s.light, &s.light_value);
        s.chunk[0] = c.x * 32 - anchor.x;
        s.chunk[1] = c.y * 32 - anchor.y;
        s.chunk[2] = c.z * 32 - anchor.z;
        std::memcpy(&out[m_count++], &s, sizeof(s));
    }
    b.flush(gpu, 0, bytes);
}

} // namespace vf::render
