#pragma once

#include "core/math.h"
#include "core/types.h"
#include "world/channel.h"
#include "world/voxel_world.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Region files (docs/architecture/08-persistence-content.md, ADR-042): 8³ chunks in one immutable
// file. A region stands alone: it holds the names of its voxel states and channels, numeric ids of
// the running engine never reach the disk. Every chunk is one zstd frame with a checksum.
//
//   u32 magic "VFRG", u32 version, i32 x, y, z, u32 table size
//   table (zstd): state names; channels (name, bits); u32 size of each of the 512 chunks
//                 (0 = absent, 1 = present with defaults only); since version 2 u64 per chunk: the tick up
//                 to which it has lived (Chunk::lived)
//   chunks: only channels that differ from their default; a missing one reads as the default of
//           today. In local order (X fastest, then Z, then Y)
namespace vf::world {

constexpr i32 kRegionShift = 3;
constexpr i32 kRegionSize = 1 << kRegionShift;
constexpr u32 kRegionChunks = 1u << (3 * kRegionShift);
constexpr u32 kRegionVersion = 2; // 1 is read, too

constexpr IVec3 region_of(IVec3 chunk) {
    return {chunk.x >> kRegionShift, chunk.y >> kRegionShift, chunk.z >> kRegionShift};
}

// Contents of one chunk at the moment of a snapshot. The data is shared with the live chunk, which
// copies a channel before it writes to it (copy on write).
struct ChunkSnapshot {
    IVec3 coord;
    u64 lived = 0;
    std::vector<std::pair<ChannelId, std::shared_ptr<const ChannelData>>> channels; // saved ones only
};

// What encoding needs from the engine. `channels` is a copy: a background save must not read the
// registry while a hot reload adds channels to it.
struct EncodeContext {
    const VoxelRegistry* registry;
    std::span<const ChannelDesc> channels;
};

// Encodes `chunks` (all of region `region`) over the previous contents of the region file (empty:
// a new region). Untouched chunks are copied without decompression. Returns false if `previous`
// is damaged. `chunk_count` receives the number of chunks in the file.
[[nodiscard]] bool encode_region(const EncodeContext& ctx, IVec3 region,
                                 std::span<const ChunkSnapshot* const> chunks, std::string_view previous,
                                 std::string* out, u32* chunk_count, std::string* error);

struct DecodeContext {
    const VoxelRegistry* registry;
    const ChannelRegistry* channels;
    bool allow_missing; // unknown states become air, unknown channels are dropped
};

struct DecodedRegion {
    std::vector<std::unique_ptr<Chunk>> chunks;
    std::vector<std::string> missing; // names of used states and channels that the engine does not know
    std::vector<std::string> lost;    // of them the states, and those whose type has other properties now
};

// Errors: damaged data, a newer format. Unknown names are listed in `missing`; without
// allow_missing the caller must then refuse the result.
[[nodiscard]] bool decode_region(const DecodeContext& ctx, IVec3 region, std::string_view data,
                                 DecodedRegion* out, std::string* error);

} // namespace vf::world
