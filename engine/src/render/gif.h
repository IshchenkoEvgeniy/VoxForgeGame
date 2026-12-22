#pragma once

#include "core/types.h"

#include <string>
#include <vector>

// Animated GIF files of rendered frames (phase 3 E5): one palette for all frames, so colours do not
// flicker, no dithering, which would add noise to flat voxel faces.
namespace vf::render {

struct GifFrame {
    std::vector<u8> rgba; // width * height * 4
    u32 delay = 4;        // hundredths of a second
};

// `transparent`: pixels with alpha below 128 stay empty. `loop`: plays for ever.
std::string encode_gif(const std::vector<GifFrame>& frames, u32 width, u32 height, bool transparent,
                       bool loop);

} // namespace vf::render
