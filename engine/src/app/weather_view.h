#pragma once

#include "core/math.h"
#include "core/types.h"
#include "render/air_draw.h"

#include <array>
#include <string_view>
#include <vector>

struct VfEngine;

// What of the weather is seen and heard, and the lights that entities carry (core:light). Presentation only
// (docs/architecture/05-rendering.md, "Погода"; ADR-094).
namespace vf {

struct AirView {
    // Heights around the eye by column, in a ring: a few are looked at again every frame.
    std::array<i32, usize{render::kRoofs} * render::kRoofs> ring{}, roofs{};
    IVec3 roofs_at{};
    bool known = false;
    u32 turn = 0;
    // How much of the weather is rain and snow here, by the biomes around.
    IVec3 mixed_at{};
    u32 mixed_epoch = ~0u;
    bool mixed = false;
    f32 rain = 0, snow = 0;

    struct Light { // of the last frame, by the entity that carries it
        u64 id = 0;
        IVec3 cell{};
        std::vector<u8> reach;
        bool used = false;
    };
    std::vector<Light> lights;
    u32 light_turn = 0;
};

void show_weather(VfEngine& e, render::AirScene* out);
void show_lights(VfEngine& e, render::AirScene* out);
// Of a loop of the weather at the ears: quieter under a roof, nothing where it does not fall.
f32 weather_volume(VfEngine& e, std::string_view sound, f32 heard, const f64 ears[3]);

// How much light from the middle of the grid gets to its cells (render::AirLight::reach). `opaque`: one byte
// a cell. One pass outwards, no search: the cost is always the same.
void spread_light(const u8* opaque, i32 radius, u8* reach);

} // namespace vf
