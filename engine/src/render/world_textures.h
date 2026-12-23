#pragma once

#include "core/types.h"
#include "model/image.h"
#include "render/buffer.h"

#include <span>
#include <string>
#include <vector>

namespace vf::blocks {
class WorldBlocks;
}
namespace vf::world {
class VoxelRegistry;
}

// How every voxel state looks, as the world shader reads it (docs/architecture/05-rendering.md,
// "Материалы и текстуры"; ADR-053): a table of states and all pictures of the content packs, one
// size, with their mips, in one buffer.
namespace vf::render {

struct StateLook { // shaders/world.slang, keep in sync
    u32 face[6];   // by mesh::Face: layer:16 | variants:8 | flags:8
    u32 color;     // RGBA8 sRGB: of faces without a picture; alpha 255
    u32 light;     // RGB, 0..15 each, 8 bits apart; flags in bits 24+: 1 = see-through pixels are cut out
};
static_assert(sizeof(StateLook) == 32);
constexpr u32 kNoLayer = 0xFFFF;
constexpr u32 kLookPlant = 1u << 25; // of StateLook::light: thin and in nobody's way, may be left out far off
constexpr u32 kLookTurns = 1u << 24; // the picture may be turned per voxel
constexpr u32 kLookSwap = 2u << 24;  // lies on its side: a log along X or Z

// A face of a block model, shaders/world.slang.
struct ModelQuad {
    f32 corner[3];
    u32 layer; // kNoLayer: the flat colour of the state
    f32 right[3];
    u32 state;
    f32 down[3];
    u32 face;
    f32 uv[2], uv_right[2], uv_down[2], pad[2];
};
static_assert(sizeof(ModelQuad) == 80);

// The table and the pictures on the CPU. `size`: side of the pictures, a power of two up to 64.
// Pictures come from files, or by file name from `images`; those that cannot be read become a checker;
// `warnings` says which.
struct WorldLooks {
    u32 size = 16;
    u32 layers = 0;
    std::vector<StateLook> states;
    std::vector<ModelQuad> quads; // like WorldBlocks::all_quads
    std::vector<u32> texels;      // per layer: size², (size/2)², ... 1
    static u32 layer_texels(u32 size);
};
WorldLooks build_looks(const world::VoxelRegistry& registry, const blocks::WorldBlocks& blocks,
                       std::vector<std::string>* warnings, const model::ImageFiles* images = nullptr);
// Bit per state: neighbours are seen through it (mesh_brick's `glass`).
std::vector<u64> see_through_states(const world::VoxelRegistry& registry);

} // namespace vf::render
