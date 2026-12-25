#pragma once

#include "core/types.h"
#include "world/blueprint.h"
#include "world/far_cell.h"
#include "world/voxel_content.h"
#include "world/voxel_world.h"

#include <array>
#include <map>
#include <memory>
#include <mutex>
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

// Voxels around the spot they stand on (y = 0 is the first open voxel above the ground): a tree, a boulder.
struct Structure {
    struct Run { // `length` voxels along X
        i8 x, y, z;
        u8 length;
        world::VoxelState state;
    };
    std::vector<Run> blocks; // fill open voxels
    std::vector<Run> soft;   // then these, where nothing stands: leaves never cut a neighbour's trunk
    i32 foot = 1;            // the ground this far from the middle must be about level
    // Seen from far away, all worked out when the recipes are read: a block of `top` on a square of `area`.
    i32 area = 0, height = 0;
    world::VoxelState top = world::kAir;
    std::vector<world::FarQuad> shape[2]; // in cells of 2 and of 4 voxels
};
// Structures reach at most this far to the sides and below, so a chunk asks only a narrow strip around it.
constexpr i32 kStructureReach = 16, kStructureHeight = 64;

// Layouts of sites that chunks asked for: speed only, a cleared cache gives the same world.
struct SiteLayout;
struct SiteCache {
    static constexpr usize kMost = 1024;
    struct Key {
        u64 seed;
        u32 kind;
        i32 x, z;
        auto operator<=>(const Key&) const = default;
    };
    std::mutex mutex;
    std::map<Key, std::shared_ptr<const SiteLayout>> known; // null: no site there
};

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
        i32 min_y, max_y;  // of the centre, max exclusive
        u32 chance = 100;  // percent of the places that have one
        u32 density = 100; // percent of the ball that is filled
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
    struct Halls { // wide rooms where a noise is above `from` (16.16); fewer towards the ends of y
        i32 scale = 0, from = 0, min_y = 0, max_y = 0; // scale 0: none
    } halls;
    struct Clefts { // narrow and deep, along the lines of a noise in some regions; closed towards min_y
        i32 scale = 0, width = 0, from = 0, min_y = 0, max_y = 0; // scale 0: none
    } clefts;
    struct Patch { // instead of the top layer where a noise is above `from` (16.16)
        world::VoxelState state;
        i32 scale, from;
    };
    struct Plant { // one of structures[first, first + count)
        u32 first, count;
        u32 chance; // of 1000 cells of the grid
    };
    struct Cover { // a voxel on the ground
        world::VoxelState state;
        world::VoxelState top; // above it; air: nothing
        u32 chance;            // of 1000 columns
        i32 clumps;            // 0: anywhere, otherwise only in spots of about this size
    };
    // What the land looks like in a climate. Of the biomes whose heights fit, the one with the nearest
    // climate is taken; where none fits, the surface of the terrain stays.
    struct Biome {
        std::string name;
        i32 temperature = 0, moisture = 0; // 16.16, like the noise
        i32 min_y = 0, max_y = 0;          // of the ground, max exclusive
        std::vector<Layer> surface;
        world::VoxelState cliff = world::kAir; // air: that of the terrain
        std::vector<Patch> patches;            // the first that fits
        std::vector<Plant> plants;
        std::vector<Cover> cover;
        u8 falls = 1;        // from the clouds, VF_FALLS_*: nothing, rain, snow. Not part of the fingerprint
        world::FarWood wood; // from `plants`, with how much of the ground they hide and how tall they are
        f32 wood_area = 0, wood_height = 0;
    };
    std::vector<Biome> biomes;
    std::vector<Cover> cave_floor, cave_ceiling; // without `top`
    i32 climate_scale = 512;
    i32 grid = 6; // at most one structure starts in a cell of this many voxels
    std::vector<Structure> structures;
    struct Site { // a building, or a dungeon of rooms (worldgen/sites.h)
        using Pieces = std::vector<std::shared_ptr<const world::Blueprint>>;
        std::string name;
        i32 grid = 256;   // at most one in a cell of this many voxels, and it lies inside the cell
        u32 chance = 500; // of 1000 cells
        std::vector<std::string> biome_names;
        std::vector<i32> biomes;          // where the entrance stands; empty: anywhere
        Pieces blueprints;                // one of them: the building, the entrance of the dungeon
        Pieces rooms;                     // go on from its joints, always under the ground
        Pieces last;                      // one of each at the end, far from the entrance
        i32 count_min = 1, count_max = 1; // pieces altogether
        i32 reach = 0;                    // rooms stay this near to the entrance on every axis
        bool ground = true;               // stands on the ground; otherwise its bottom is at min_y..max_y
        i32 min_y = 0, max_y = 0;
        i32 slope = 4;                              // the ground under it is this uneven at most
        world::VoxelState foundation = world::kAir; // under it, where the ground is lower
    };
    std::vector<Site> sites;
    std::shared_ptr<const world::StateTurns> turns; // null without sites
    std::shared_ptr<SiteCache> site_cache;          // too
    u64 fingerprint = 0; // of the recipe with state names: tells whether a save fits
};

// Reads <pack>/worldgen/*.toml of all packs: one table per terrain. Collects every error.
// `structures`: also all of <pack>/structures/*.toml by name, each with its variants.
using StructureSet = std::map<std::string, std::vector<Structure>, std::less<>>;
[[nodiscard]] bool load_terrains(std::span<const world::ContentPack> packs,
                                 const world::VoxelRegistry& registry, std::vector<Terrain>* out,
                                 std::vector<std::string>* errors, StructureSet* structures = nullptr,
                                 const world::BlueprintSet* blueprints = nullptr);

// Height of the ground: the first open voxel above it.
// It may rise above base + amplitude only by mountain_amplitude.
i32 terrain_height(const Terrain& t, u64 seed, i32 x, i32 z);

// Index into t.biomes, -1: none.
i32 biome_at(const Terrain& t, u64 seed, i32 x, i32 z);

// The land as seen from far away: side * side cells of `step` voxels, X fastest, the first one with its
// corner at x, z. Trees stand where chunks put them while cells are small; wider ones know only how dense
// they are. Thread-safe.
// Cells narrower than kFarTrees come with every single tree on them, wider ones with a roof of crowns.
constexpr i32 kFarTrees = 16;
void sample_far(const Terrain& t, u64 seed, i32 x, i32 z, i32 step, i32 side, world::FarCell* out,
                std::vector<world::FarTree>* trees);

// Thread-safe. The chunk is not marked as unsaved: it can always be made again.
std::unique_ptr<world::Chunk> generate_chunk(const Terrain& t, u64 seed,
                                             const world::ChannelRegistry& channels, IVec3 chunk);

} // namespace vf::worldgen
