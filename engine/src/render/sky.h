#pragma once

#include "render/math3d.h"

// The sky and the light of the world by the height of the sun (docs/architecture/05-rendering.md, ADR-081).
// Linear colours; the shaders only apply them (world_common.slang).
namespace vf::render {

struct SkyLight {
    Vec3 to_sun;                  // where the disc of the sun stands; the moon is opposite
    Vec3 to_light;                // the sun or the moon, whichever lights the world
    Vec3 direct;                  // of that light
    Vec3 below, above;            // what comes from everywhere, on faces that look down and up
    Vec3 ground, horizon, zenith; // of the sky itself
    Vec3 dusk;                    // at the horizon on the side of the sun
    f32 sun = 1;                  // how bright its disc and the glare around it are
    f32 stars = 0;                // and the moon
    f32 brightness = 1;           // of the whole, for what has no light of its own: water around the eye
};

// By day, whatever the direction: the light of a world without a clock.
SkyLight day_sky(Vec3 to_sun);
// `to_sun`: unit length, y below 0 at night.
SkyLight sky_at(Vec3 to_sun);

// Clouds take the sun away and make the rest grey; lightning (0..1) lights all of it. Both 0: nothing
// changes.
void cover(SkyLight* s, f32 clouds, f32 flash);

} // namespace vf::render
