#pragma once

#include "core/math.h"
#include "core/types.h"
#include "mesh/mesher.h"
#include "render/buffer.h"

#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace vf::jobs {
class Pool;
}
namespace vf::voxel {
class Volume;
}
namespace vf::model {
struct Model;
}

// GPU meshes of the model shown in the viewport (chapter 11, "Вьюпорт"): one arena buffer holds,
// per non-empty brick, its padded occupancy bits (AO) followed by its 8-byte quads. Only bricks
// changed since the last frame are remeshed (and their 26 neighbours: faces and AO read across
// the border), in parallel on the job pool; the main thread only uploads the results.
namespace vf::render {

// Arena words of one brick: occupancy (mesh::kOccupancyWords), then 2 words per quad.
struct BrickDraw {
    u32 part = 0; // MeshSource::id
    IVec3 origin; // model voxel coordinates of the brick's corner, part offset applied
    u32 base = 0; // arena word offset
    u32 face_start[6] = {};
    u32 face_count[6] = {};
};

// One volume to mesh: a part of the model, or the selection mask drawn over it.
struct MeshSource {
    u32 id = 0;                      // stable key of the volume (part id)
    voxel::Volume* volume = nullptr; // change tracking is turned on and consumed
    IVec3 offset{};                  // added to the brick origins (model coordinates)
    bool visible = true;             // counted in the statistics (what to draw is up to the caller)
    u32 variant = 0;                 // another value: another volume under the same id, mesh it all
};

struct MeshStats {
    u32 bricks = 0; // bricks with faces
    u64 quads = 0;
    u32 meshed = 0;      // bricks meshed by the last update
    u32 pending = 0;     // left for the next frames (bounded work per frame)
    f64 mesh_ms = 0;     // wall time of the last update's meshing + upload
    u64 arena_bytes = 0; // capacity
    u64 arena_used_bytes = 0;
};

class ModelMeshes {
  public:
    ModelMeshes();
    ~ModelMeshes();
    bool init(const Gpu& gpu, std::string* error);
    void shutdown(const Gpu& gpu);

    // Brings the meshes of `doc` (0 = none) up to date. `frame` is the frame being recorded;
    // `completed` the last frame the GPU finished (ranges freed before it are reused).
    void update(const Gpu& gpu, model::Model* model, u32 doc, jobs::Pool& pool, u64 frame, u64 completed);
    // The same for any volumes; `doc` = 0 drops everything, a different key drops the cache.
    void update_sources(const Gpu& gpu, std::span<const MeshSource> sources, u32 doc, jobs::Pool& pool,
                        u64 frame, u64 completed, const u64* glass = nullptr);

    // All bricks in a fixed order: by source, then by position.
    const std::vector<BrickDraw>& draws() const { return m_draws; }
    VkDeviceAddress arena_address() const { return m_arena.address; }
    const MeshStats& stats() const { return m_stats; }

  private:
    struct Entry {
        u32 base = 0, words = 0;
        u32 face_start[6] = {}, face_count[6] = {};
    };
    struct PartCache {
        std::unordered_map<u64, Entry> bricks; // brick key -> arena range
        std::vector<u64> pending;              // sorted keys still to mesh
        u32 variant = 0;
    };
    void clear_all(u64 frame);
    void free_part(PartCache& pc, u64 frame);
    bool grow(const Gpu& gpu, u32 min_words, u64 frame);

    HostBuffer m_arena;
    RangeAllocator m_alloc;
    struct Retired {
        HostBuffer buffer;
        u64 frame;
    };
    std::vector<Retired> m_retired; // old arenas still read by frames in flight
    u32 m_doc = 0;
    std::unordered_map<u32, PartCache> m_parts; // by part id
    std::vector<BrickDraw> m_draws;
    MeshStats m_stats;

    // Meshing work of one update, reused between frames.
    struct Job {
        const voxel::Volume* volume = nullptr;
        IVec3 brick;
        u32 part = 0;
        u64 key = 0;
    };
    std::vector<Job> m_jobs;
    std::vector<MeshSource> m_sources; // update(model): the parts as sources
    std::vector<u64> m_glass;          // see-through colours (model::glass_mask)
    u32 m_glass_version = 0;           // another set of them: every brick is meshed again
    std::vector<std::unique_ptr<mesh::BrickMesh>> m_results;
    std::vector<std::unique_ptr<mesh::Scratch>> m_scratch;
};

} // namespace vf::render
