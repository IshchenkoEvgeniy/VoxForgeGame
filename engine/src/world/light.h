#pragma once

#include "core/types.h"
#include "voxel/brick.h"

#include <vector>

// Voxel light of one chunk (docs/architecture/06-world-systems.md, "Свет"; ADR-053): sky and RGB of
// light sources, 0..15 each, by flood fill. A pure function of the chunk and its 26 neighbours, since
// light reaches 15 voxels; derived data, never saved. So far only the renderer uses it.
namespace vf::world {

class VoxelRegistry;

// sky | r << 4 | g << 8 | b << 12
constexpr u32 kLightSide = 36;                   // the chunk and two voxels around it
constexpr u32 light_index(i32 x, i32 y, i32 z) { // chunk coordinates, -2..33
    return static_cast<u32>((x + 2) + 36 * ((z + 2) + 36 * (y + 2)));
}

// What a state does to light, flat (4 bytes per state).
struct LightTraits {
    u8 cost = 1;        // lost per step into this voxel; 255: opaque
    bool holds = false; // stops the full light that falls from the sky
    u8 emit[3] = {};
};
std::vector<LightTraits> light_traits(const VoxelRegistry& registry);

struct LightScratch {
    std::vector<u16> states; // 64³ around the chunk
    std::vector<u8> cost, level;
    std::vector<u32> queue;
    std::vector<u16> brick;
};

// around[(dy + 1) * 9 + (dz + 1) * 3 + dx + 1], nullptr: air. `roof`: for the 64 x 64 columns from
// (-16, -16) on, X fastest: the lowest height (chunk coordinates) above which the column is open to the
// sky, <= 48 if nothing above the region covers it. `out`: kLightSide³ values. Returns true and
// writes out[0] only if all of them are equal.
bool compute_light(const voxel::Brick* const (&around)[27], const i32* roof,
                   const std::vector<LightTraits>& traits, LightScratch* s, u16* out);

} // namespace vf::world
