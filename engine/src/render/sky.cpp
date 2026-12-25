#include "render/sky.h"

#include <algorithm>

namespace vf::render {
namespace {

f32 rise(f32 from, f32 to, f32 at) {
    const f32 t = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
Vec3 mix(Vec3 a, Vec3 b, f32 t) {
    return a * (1 - t) + b * t;
}

} // namespace

SkyLight day_sky(Vec3 to_sun) {
    SkyLight s;
    s.to_sun = s.to_light = to_sun;
    s.direct = Vec3{1.0f, 0.93f, 0.8f} * 0.85f;
    s.below = {0.30f, 0.28f, 0.26f};
    s.above = {0.46f, 0.53f, 0.64f};
    s.ground = {0.42f, 0.47f, 0.52f};
    s.horizon = {0.62f, 0.74f, 0.86f};
    s.zenith = {0.16f, 0.34f, 0.68f};
    return s;
}

SkyLight sky_at(Vec3 to_sun) {
    SkyLight s = day_sky(to_sun);
    const f32 up = to_sun.y;
    const f32 day = rise(-0.22f, 0.22f, up);    // of the light from everywhere
    const f32 low = 1 - rise(0.05f, 0.45f, up); // the light goes a long way through the air: warm
    s.below = mix({0.020f, 0.024f, 0.036f}, s.below, day);
    s.above = mix({0.042f, 0.056f, 0.095f}, s.above, day);
    s.ground = mix({0.006f, 0.008f, 0.014f}, s.ground, day);
    s.horizon = mix({0.016f, 0.024f, 0.046f}, s.horizon, day);
    s.zenith = mix({0.003f, 0.005f, 0.014f}, s.zenith, day);
    if (up > 0) { // both are gone at the horizon, where one takes over from the other
        s.direct = mix(s.direct, Vec3{1.0f, 0.52f, 0.24f} * 0.85f, low) * rise(0.0f, 0.18f, up);
    } else {
        s.to_light = to_sun * -1.0f;
        s.direct = Vec3{0.045f, 0.060f, 0.100f} * rise(0.05f, 0.35f, -up);
    }
    s.dusk = Vec3{0.95f, 0.36f, 0.10f} * (rise(-0.28f, -0.02f, up) * (1 - rise(0.05f, 0.42f, up)));
    s.sun = rise(-0.10f, 0.02f, up);
    s.stars = 1 - rise(-0.26f, -0.04f, up);
    s.brightness = 0.06f + 0.94f * day;
    return s;
}

void cover(SkyLight* s, f32 clouds, f32 flash) {
    if (clouds > 0) {
        const auto grey = [&](Vec3 c, f32 share, f32 bright) {
            const f32 l = (c.x * 0.3f + c.y * 0.55f + c.z * 0.15f) * bright;
            return mix(c, Vec3{0.95f, 1.0f, 1.07f} * l, share * clouds);
        };
        const f32 heavy = rise(0.25f, 1.0f, clouds);
        s->direct = s->direct * (1 - 0.92f * heavy);
        s->below = grey(s->below, 0.8f, 0.85f);
        s->above = grey(s->above, 0.8f, 0.85f);
        s->ground = grey(s->ground, 0.9f * heavy, 0.75f);
        s->horizon = grey(s->horizon, 0.9f * heavy, 0.70f);
        s->zenith = grey(s->zenith, 0.9f * heavy, 1.10f);
        s->dusk = s->dusk * (1 - 0.9f * heavy);
        s->sun *= 1 - heavy;
        s->stars *= 1 - heavy;
    }
    if (flash > 0) {
        const Vec3 light = Vec3{0.62f, 0.70f, 0.95f} * (0.55f * flash);
        s->above = s->above + light;
        s->below = s->below + light * 0.5f;
        s->horizon = s->horizon + light * 0.7f;
        s->zenith = s->zenith + light * 0.5f;
    }
}

} // namespace vf::render
