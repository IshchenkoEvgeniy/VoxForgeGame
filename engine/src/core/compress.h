#pragma once

#include "core/types.h"

#include <string>
#include <string_view>

// zstd wrapper (ADR-026): model files (.vfmodel.bin) and undo deltas. One zstd frame per call,
// with the content size and a checksum, so corrupt data is detected on decompression.
namespace vf::compress {

constexpr i32 kLevelFast = 1;    // undo deltas: on every edit
constexpr i32 kLevelDefault = 3; // files (docs/architecture/04: level 3; archives 19 in the background)

std::string zstd_compress(std::string_view src, i32 level);
// Fails on corrupt data or a frame larger than `max_size`.
bool zstd_decompress(std::string_view src, usize max_size, std::string* out, std::string* error);

} // namespace vf::compress
