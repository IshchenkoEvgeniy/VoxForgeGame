#pragma once

#include "core/types.h"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Pictures for the model editor: decoding (PNG and JPEG through stb_image, ADR-026) and reduction
// to a palette. Files are not trusted: sizes are bounded, errors say what is wrong.
namespace vf::model {

struct Model;

constexpr i32 kMaxImageSide = 8192;

struct Image {
    i32 width = 0, height = 0;
    std::vector<u32> pixels; // r | g << 8 | b << 16 | a << 24, row by row from the top-left

    u32 at(i32 x, i32 y) const {
        return pixels[static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)];
    }
};
// Pictures that are not files, by file name: whoever would read one of them looks here first.
using ImageFiles = std::map<std::string, std::shared_ptr<const Image>, std::less<>>;
constexpr u32 pack_rgba(u32 r, u32 g, u32 b, u32 a) {
    return r | g << 8 | b << 16 | a << 24;
}

bool decode_image(std::string_view data, Image* out, std::string* error);
std::string encode_png(const Image& img); // empty: failed
bool load_image(std::string_view path, Image* out, std::string* error);
// Nearest-pixel resize (pixel art keeps its edges).
Image resize_image(const Image& img, i32 width, i32 height);

// Palette indices of `colors` (packed RGBA; alpha below 128 = empty, otherwise opaque). At most
// `max_colors` different colours are kept (median cut); exact matches reuse palette entries, the
// others are added. max_colors 0: only the colours the palette already has (the nearest one).
// Fails if the palette is full or, with 0, has no colours.
bool quantize_to_palette(Model& m, const std::vector<u32>& colors, u32 max_colors, std::vector<u16>* out,
                         std::string* error);

} // namespace vf::model
