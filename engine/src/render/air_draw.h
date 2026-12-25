#pragma once

#include "core/math.h"
#include "core/types.h"
#include "render/buffer.h"
#include "render/math3d.h"

#include <span>
#include <vector>

// Weather and carried lights for the shaders (docs/architecture/05-rendering.md, "Погода"; ADR-094): one
// buffer a frame. The drops are not in it: the vertex shader finds their places.
namespace vf::render {

constexpr u32 kAirLights = 8;
constexpr i32 kLightGrid = 32; // cells a side
constexpr i32 kRoofs = 64;     // columns a side

struct AirLight {
    f64 pos[3] = {};
    Vec3 color{};
    f32 radius = 0;
    IVec3 corner{};            // of the grid, voxels
    std::span<const u8> reach; // kLightGrid^3, x then z then y: 0 a wall, 1 dark .. 255 all of it
};
struct AirScene {
    f32 clouds = 0, rain = 0, snow = 0, fog = 0; // 0..1
    f32 wet = 0, white = 0;
    f32 wind[2] = {};
    f64 drift[2] = {}; // metres
    f32 flash = 0;     // of lightning
    bool bolt = false;
    f64 bolt_at[3] = {};
    f32 bolt_look = 0.5f; // 0..1: which way it bends
    // The roofs around the eye: voxel height below which nothing falls, kRoofs^2, x then z.
    IVec3 roofs_at{}; // y is not used
    std::span<const i32> roofs;
    std::vector<AirLight> lights;
};
struct AirDrops { // as in DropPush of world.slang
    u32 drops = 0, splashes = 0, flakes = 0;
    u32 all() const { return drops + splashes + flakes; }
};

class AirDraw {
  public:
    void shutdown(const Gpu& gpu);
    void prepare(const Gpu& gpu, const AirScene& scene, Vec3 eye, IVec3 anchor, f64 seconds, u32 slot);
    AirDrops drops() const { return m_drops; }
    VkDeviceAddress data(u32 slot) const { return m_used ? m_slots[slot].address : 0; } // 0: nothing of it

  private:
    HostBuffer m_slots[2]; // kFramesInFlight
    AirDrops m_drops;
    bool m_used = false;
};

} // namespace vf::render
