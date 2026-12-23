#pragma once

#include "core/math.h"
#include "core/types.h"
#include "render/buffer.h"
#include "render/math3d.h"
#include "world/far_cell.h"

#include <array>
#include <memory>
#include <unordered_map>
#include <vector>

namespace vf::jobs {
class Pool;
}

// The land beyond the loaded chunks (docs/architecture/05-rendering.md, "Даль"; ADR-068): squares of cells
// that grow with the distance, straight from the recipe of the world. Only a view: nothing is loaded, and
// what players have changed is not seen there. Where chunks are on the screen, the shader leaves it out.
namespace vf::render {

class Occlusion;
class WorldMeshes;

struct FarSource {              // of worldgen, which render does not know
    const void* land = nullptr; // nullptr: the world has no recipe
    u64 seed = 0;
    void (*sample)(const void* land, u64 seed, i32 x, i32 z, i32 step, i32 side, world::FarCell* out,
                   std::vector<world::FarTree>* trees) = nullptr;
    i32 (*height)(const void* land, u64 seed, i32 x, i32 z) = nullptr;
    bool operator==(const FarSource&) const = default;
};

struct FarStats {
    u32 tiles = 0;   // on the GPU
    u32 drawn = 0;   // by the last frame
    u32 pending = 0; // wanted, not built yet
    u64 quads = 0, quads_drawn = 0;
    f64 build_ms = 0; // last frame
};

using FarColors = std::vector<std::array<u32, 2>>; // by state: top, side; RGB8 sRGB

class FarLand {
  public:
    static constexpr i32 kCells = 64; // along a side of a tile
    static constexpr i32 kStep = 2;   // voxels per cell of the finest tiles; doubles with every level
    static constexpr i32 kLevels = 5;

    void shutdown(const Gpu& gpu);
    // Picks what to draw, has what is missing built in the background (`all`: at once) and fills the data of
    // the slot. Positions are relative to `anchor`. False: nothing to draw.
    bool prepare(const Gpu& gpu, u32 slot, const FarSource& source, u32 epoch, f32 distance,
                 const WorldMeshes& world, const Mat4& view_proj, Vec3 eye, IVec3 anchor, f32 fade_start,
                 bool all, jobs::Pool& pool, u64 frame, u64 completed, Occlusion& occlusion);
    // The pipeline and the indices of quads are bound, the constants are pushed.
    void draw(VkCommandBuffer cmd) const;
    VkDeviceAddress data(u32 slot) const { return m_slots[slot].address; }
    // Land stands everywhere up to the horizon, coarse in places.
    bool whole() const { return m_whole; }
    const FarStats& stats() const { return m_stats; }

  private:
    struct Quad {  // shaders/world.slang, vs_far
        u32 place; // x:12 | z:12 | face:3 | low bits of a:5; x and z from kReach voxels before the tile on
        u32 rise;  // y:16 (signed) | b:16
        u32 color; // RGB8, sRGB | high bits of a:8
    };
    static constexpr i32 kReach = 32; // crowns hang over the edge
    static_assert(sizeof(Quad) == 12);
    struct Tile {
        i32 level = 0, x = 0, z = 0; // in tiles of the level
        u32 page = 0, base = 0, quads = 0;
        u32 count[5] = {}; // by kFaces: +X -X +Y +Z -Z, one after the other
        i32 low = 0, high = 0;
        bool ready = false;
        u64 used = 0; // frame
    };
    struct Page {
        HostBuffer buffer;
        RangeAllocator alloc;
    };
    struct Want {
        u64 key;
        i32 level, x, z;
        f32 away;
    };
    struct Build {
        u64 key;
        i32 level, x, z;
        std::vector<Quad> quads;
        i32 low, high;
        u32 count[5];
        // What a background job needs.
        FarSource source;
        std::shared_ptr<const FarColors> colors;
        u64 handle = 0;
    };
    struct TileData { // shaders/world.slang, FarTile
        i32 origin[3];
        i32 step;
        u64 quads;
        u64 pad;
    };
    static constexpr i32 kMask = 96; // columns of chunks along a side of the mask
    struct Header {                  // shaders/world.slang, FarFrame
        u64 tiles;
        u64 pad;
        i32 corner[2]; // of the mask, voxels relative to the anchor
        i32 pad2[2];
        u32 mask[kMask * kMask / 32]; // a bit per column: its chunks are drawn
    };
    static u64 key_of(i32 level, i32 x, i32 z) {
        return static_cast<u64>(level) << 60 | static_cast<u64>(x & 0x3FFFFFFF) << 30 |
               static_cast<u64>(z & 0x3FFFFFFF);
    }
    bool visit(i32 level, i32 x, i32 z, f32 distance, u64 frame);
    static void build(Build* b);
    void drop_builds();
    bool store(const Gpu& gpu, const Build& b, u64 frame);
    void clear(u64 frame);
    bool covered(const Tile& t, IVec3 anchor) const; // chunks stand everywhere on it
    void find_columns(const WorldMeshes& world, IVec3 anchor);

    FarSource m_source;
    u32 m_epoch = 0;
    std::unordered_map<u64, Tile> m_tiles;
    std::vector<std::unique_ptr<Page>> m_pages;
    std::vector<Want> m_wanted;
    std::unordered_map<u64, std::unique_ptr<Build>> m_builds; // under way
    std::shared_ptr<const FarColors> m_colors;
    jobs::Pool* m_pool = nullptr;
    std::vector<u64> m_draw;
    std::vector<const Tile*> m_near_first;
    struct Call {
        u32 first, quads, tile;
    };
    std::vector<Call> m_calls;
    f32 m_eye[2] = {}; // voxels of the world
    struct Span {
        i32 low, high; // chunks the ground of a column goes through
    };
    std::unordered_map<u64, Span> m_spans;
    std::vector<u32> m_mask;
    IVec3 m_mask_anchor{};
    u64 m_mask_revision = ~0ull;
    HostBuffer m_slots[2]; // kFramesInFlight
    bool m_full = false;
    bool m_whole = false;
    f32 m_fade_start = 0; // metres aside from which it is seen between the chunks
    FarStats m_stats;
};

} // namespace vf::render
