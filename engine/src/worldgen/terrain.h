#pragma once

#include "core/types.h"
#include "world/voxel_content.h"
#include "world/voxel_world.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Simple terrain (docs/architecture/06-world-systems.md, ADR-043): layers over a height map, a
// fluid level, caves, veins. A chunk depends only on the seed, the recipe and its coordinates,
// never on other chunks: any order and any thread give the same world, and what crosses a chunk
// border is computed by each chunk for its own part.
namespace vf::worldgen {

// Part of the fingerprint: raise it when the same recipe starts to give other terrain.
constexpr u32 kTerrainVersion = 1;

struct Terrain {
    std::string name; // "core:hills"
    struct Layer {
        world::VoxelState state;
        i32 depth;
    };
    struct Vein {
        world::VoxelState state;
        i32 radius_min, radius_max; // <= 16: reaches only the neighbour chunks
        u32 per_chunk;
        i32 min_y, max_y; // of the centre, max exclusive
    };
    i32 base = 0, amplitude = 0, scale = 256;
    u32 octaves = 4;
    // Mountain country: rises where a wide noise is above `mountain_from` (16.16), in ridges.
    i32 mountain_amplitude = 0; // 0: none
    i32 mountain_scale = 1024;
    i32 mountain_from = 0;
    std::vector<Layer> surface; // from the top down
    std::vector<Layer> peak;    // instead of `surface` from about peak_from up
    i32 peak_from = 0;
    world::VoxelState cliff = world::kAir; // instead of the surface where the ground rises steeper
    i32 cliff_slope = 0;                   // voxels up per voxel, 16.16; 0: no cliffs
    world::VoxelState rock = world::kAir;
    world::VoxelState fluid = world::kAir;
    i32 fluid_level = 0; // fluid fills open voxels with y < fluid_level
    i32 cave_scale = 0;  // 0: no caves
    i32 cave_width = 0;  // 16.16
    std::vector<Vein> veins;
    u64 fingerprint = 0; // of the recipe with state names: tells whether a save fits
};

// Reads <pack>/worldgen/*.toml of all packs: one table per terrain. Collects every error.
[[nodiscard]] bool load_terrains(std::span<const world::ContentPack> packs,
                                 const world::VoxelRegistry& registry, std::vector<Terrain>* out,
                                 std::vector<std::string>* errors);

// Height of the ground: the first open voxel above it.
// It may rise above base + amplitude only by mountain_amplitude.
i32 terrain_height(const Terrain& t, u64 seed, i32 x, i32 z);

// Thread-safe. The chunk is not marked as unsaved: it can always be made again.
std::unique_ptr<world::Chunk> generate_chunk(const Terrain& t, u64 seed,
                                             const world::ChannelRegistry& channels, IVec3 chunk);

} // namespace vf::worldgen
