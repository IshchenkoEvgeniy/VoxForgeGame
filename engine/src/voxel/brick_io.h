#pragma once

#include "core/bytes.h"
#include "core/types.h"
#include "voxel/brick.h"

#include <string>

// Binary form of one brick (model files, undo deltas):
//   u8 mode: 0 uniform  -> u16 value
//            1 paletted -> u8 bits (1/2/4/8), u16 count, u16 palette[count], u64 words[512 * bits]
//            2 raw16    -> u16 values[32768] (local_index order)
// The writer stores the brick as it is (compact it first for canonical files). The reader
// validates everything and rebuilds the brick in canonical form.
namespace vf::voxel {

void write_brick(const Brick& b, ByteWriter& w);
// `scratch` holds kBrickVolume values.
bool read_brick(ByteReader& r, Brick* out, u16* scratch, std::string* error);

} // namespace vf::voxel
