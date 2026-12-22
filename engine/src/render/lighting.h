#pragma once

#include "core/types.h"

namespace vf::render {

// How the model is lit. Solid: flat palette colours for editing. Studio: materials, a key light that
// follows the camera, a fill and a rim. Sun: materials under a sun fixed in the model's space.
enum class Shading : u8 { Solid, Studio, Sun };

struct Lighting {
    Shading shading = Shading::Solid;
    f32 sun_yaw = 0.7f, sun_pitch = 0.8f; // radians: where the sun stands (yaw 0: in front, +Z)
    bool shadows = true, glow = true;     // Studio and Sun only
};

} // namespace vf::render
