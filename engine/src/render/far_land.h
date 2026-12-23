#pragma once

#include "core/math.h"
#include "core/types.h"
#include "render/buffer.h"
#include "render/math3d.h"
#include "world/far_cell.h"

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
    void (*sample)(const void* land, u64 seed, i32 x, i32 z, i32 step, i32 side,
                   world::FarCell* out) = nullptr;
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

class FarLand {
  public:
    static constexpr i32 kCells = 64; // along a side of a tile
    static constexpr i32 kStep = 4;   // voxels per cell of the finest tiles; doubles with every level
    static constexpr i32 kLevels = 4;
    static constexpr u32 kTilesPerFrame = 3, kTilesAtFirst = 12; // until there is a horizon

    void shutdown(const Gpu& gpu);
    // Picks what to draw, builds some of what is missing (`all`: everything) and fills the data of the slot.
    // Positions are relative to `anchor`. False: nothing to draw.
    bool prepare(const Gpu& gpu, u32 slot, const FarSource& source, u32 epoch, f32 distance,
                 const WorldMeshes& world, const Mat4& view_proj, Vec3 eye, IVec3 anchor, bool all,
                 jobs::Pool& pool, u64 frame, u64 completed, Occlusion& occlusion);
    // The pipeline and the indices of quads are bound, the constants are pushed.
    void draw(VkCommandBuffer cmd) const;
    VkDeviceAddress data(u32 slot) const { return m_slots[slot].address; }
    const FarStats& stats() const { return m_stats; }

  private:
    struct Quad {  // shaders/world.slang, vs_far
        u32 place; // x:7 | z:7 | face:3 | down:15
        i32 top;
        u32 color; // RGB8, sRGB
    };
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
    struct Build {
        u64 key;
        i32 level, x, z;
        f32 away;
        std::vector<Quad> quads;
        i32 low, high;
        u32 count[5];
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
    void build(Build* b, const WorldMeshes& world) const;
    bool store(const Gpu& gpu, const Build& b, u64 frame);
    void clear(u64 frame);
    bool covered(const Tile& t, IVec3 anchor) const; // chunks stand everywhere on it
    void find_columns(const WorldMeshes& world, IVec3 anchor);

    FarSource m_source;
    u32 m_epoch = 0;
    std::unordered_map<u64, Tile> m_tiles;
    std::vector<std::unique_ptr<Page>> m_pages;
    std::vector<Build> m_wanted;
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
    FarStats m_stats;
};

} // namespace vf::render
