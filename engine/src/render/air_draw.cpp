#include "render/air_draw.h"

#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>

namespace vf::render {
namespace {

constexpr u32 kDrops = 9000, kSplashes = 2500, kFlakes = 9000; // at full strength
constexpr f64 kDropBox[3] = {40, 24, 40};                      // world.slang
constexpr usize kGridBytes = usize{kLightGrid} * kLightGrid * kLightGrid;

struct Light { // world_common.slang, CarriedLight
    f32 at[4], color[4];
    i32 corner[4];
};
struct Air { // world_common.slang
    f32 drift[4], bolt[4];
    i32 roofs_at[4];
    f32 eye[4];
    Light lights[kAirLights];
    f32 roofs[kRoofs * kRoofs];
    u8 reach[kAirLights * kGridBytes];
};
static_assert(offsetof(Air, roofs) == 64 + 48 * kAirLights && offsetof(Air, reach) == 64 + 48 * 8 + 16384);

} // namespace

void AirDraw::shutdown(const Gpu& gpu) {
    for (HostBuffer& b : m_slots) {
        b.destroy(gpu);
    }
}

void AirDraw::prepare(const Gpu& gpu, const AirScene& s, Vec3 eye, IVec3 anchor, f64 seconds, u32 slot) {
    m_drops = {};
    const bool falls = (s.rain > 0 || s.snow > 0) && s.roofs.size() == usize{kRoofs} * kRoofs;
    m_used = falls || s.bolt || !s.lights.empty();
    if (!m_used) {
        return;
    }
    HostBuffer& b = m_slots[slot];
    if (b.size == 0) {
        std::string error;
        if (!b.create(gpu, sizeof(Air), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
            VF_WARN("render", "weather: {}", error);
            m_used = false;
            return;
        }
    }
    auto* out = reinterpret_cast<Air*>(b.mapped);
    const f64 anchors[3] = {static_cast<f64>(anchor.x), static_cast<f64>(anchor.y),
                            static_cast<f64>(anchor.z)};
    const f64 eyes[3] = {static_cast<f64>(eye.x), static_cast<f64>(eye.y), static_cast<f64>(eye.z)};
    f32 drift[4] = {}, within[4] = {}, bolt[4] = {};
    for (u32 i = 0; i < 3; ++i) {
        within[i] = static_cast<f32>(std::fmod(anchors[i] + eyes[i], kDropBox[i]));
        bolt[i] = static_cast<f32>(s.bolt_at[i] - anchors[i]);
    }
    drift[0] = static_cast<f32>(std::fmod(s.drift[0], kDropBox[0]));
    drift[2] = static_cast<f32>(std::fmod(s.drift[1], kDropBox[2]));
    drift[3] = static_cast<f32>(std::fmod(seconds, 4096.0)); // whole boxes for both speeds
    bolt[3] = s.bolt ? 0.01f + s.bolt_look : 0;
    std::memcpy(out->drift, drift, sizeof(drift));
    std::memcpy(out->eye, within, sizeof(within));
    std::memcpy(out->bolt, bolt, sizeof(bolt));
    const u32 count = std::min(static_cast<u32>(s.lights.size()), kAirLights);
    const i32 at[4] = {s.roofs_at.x - anchor.x, 0, s.roofs_at.z - anchor.z, static_cast<i32>(count)};
    std::memcpy(out->roofs_at, at, sizeof(at));
    for (u32 k = 0; k < count; ++k) {
        const AirLight& l = s.lights[k];
        const IVec3 corner = l.corner - anchor;
        const Light w{{static_cast<f32>(l.pos[0] - anchors[0]), static_cast<f32>(l.pos[1] - anchors[1]),
                       static_cast<f32>(l.pos[2] - anchors[2]), l.radius},
                      {l.color.x, l.color.y, l.color.z, 0},
                      {corner.x, corner.y, corner.z, 0}};
        std::memcpy(&out->lights[k], &w, sizeof(w));
        std::memcpy(out->reach + k * kGridBytes, l.reach.data(), std::min(l.reach.size(), kGridBytes));
    }
    if (falls) {
        for (usize i = 0; i < s.roofs.size(); ++i) {
            out->roofs[i] = static_cast<f32>(s.roofs[i] - anchor.y);
        }
        const auto some = [](u32 all, f32 part) {
            return static_cast<u32>(static_cast<f32>(all) * std::clamp(part, 0.0f, 1.0f));
        };
        m_drops = {some(kDrops, s.rain), some(kSplashes, s.rain), some(kFlakes, s.snow)};
    }
    b.flush(gpu, 0, sizeof(Air));
}

} // namespace vf::render
