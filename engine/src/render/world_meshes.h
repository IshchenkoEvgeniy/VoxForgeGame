#pragma once

#include "core/math.h"
#include "core/types.h"
#include "mesh/mesher.h"
#include "model/image.h"
#include "render/buffer.h"
#include "render/camera.h"
#include "render/far_land.h"
#include "render/fluid_mesh.h"
#include "render/occlusion.h"
#include "world/light.h"
#include "world/voxel_world.h"

#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vf::jobs {
class Pool;
}
namespace vf::blocks {
class WorldBlocks;
}
namespace vf::world {
class VoxelRegistry;
} // namespace vf::world

// Chunks of the voxel world on the GPU (docs/architecture/05-rendering.md, ADR-053). Only chunks
// that changed are meshed again, with their neighbours, a bounded number per frame: edited ones first,
// then the nearest. Everything visible is drawn with one indirect call.
namespace vf::render {

// What of the world is shown. `epoch` changes when the voxel types do.
struct WorldScene {
    world::VoxelWorld* world = nullptr; // its list of changed chunks is consumed
    const world::VoxelRegistry* registry = nullptr;
    const blocks::WorldBlocks* blocks = nullptr;
    const model::ImageFiles* images = nullptr; // pictures that are not files
    u32 epoch = 0;
    // `blocks` and `registry` live as long as the renderer: meshes and light may be made in the background.
    bool background = false;
    // A world among models: a voxel is `scale` units of the camera wide, its corner 0, 0, 0 at `origin`.
    f32 scale = 1;
    Vec3 origin{};
    bool cut = false; // only voxels below cut_y; cut ones get a lid
    i32 cut_y = 0;
    bool mark = false; // a frame around this voxel, and cracks (0..1) in it
    IVec3 mark_at{};
    f32 cracks = 0;
    FarSource far;              // the land beyond the loaded chunks
    f32 far_distance = 0;       // metres; 0: none, then the fog closes at fog_end
    f32 plants = 0;             // metres at which plants (kLookPlant) are gone; 0: never
    f32 leaves = 96;            // metres from which leaves are drawn without holes, like solid cubes
    f32 fade_end = 0, fade = 0; // metres aside where the far land takes over, and over how many; 0: at once
    f64 seconds = 0;            // moves the waves
    u32 shadows = 0;            // shadow maps of the sun, up to 3; only with `clock`
    bool clock = false;         // the sky goes by `to_sun`; otherwise day, the sun as in Lighting
    Vec3 to_sun{};
    u32 eye_in = 0; // the state of the fluid around the eye; 0: none
    f32 fog_end[2] =
        {}; // metres aside and up: from there on only the sky, over the edge of the world; 0: none
};

struct WorldStats {
    u32 chunks = 0;  // with faces
    u32 pending = 0; // waiting to be meshed
    u32 meshed = 0;  // by the last frame
    u32 lit = 0;     // light computed by the last frame
    u32 dark = 0;    // light out of date
    u32 models = 0;  // faces of block models
    u32 visible = 0; // drawn by the last frame
    u64 quads = 0, quads_drawn = 0;
    f64 mesh_ms = 0; // last frame: finding changes, meshing, light, upload
    f64 light_ms = 0, cull_ms = 0;
    u64 memory_bytes = 0, memory_used_bytes = 0;
    bool on_card = true; // the meshes lie in the memory of the graphics card
};

// Faces of the layer below the cut that the voxels above hide: the lid of cut stone. Greedy quads as
// from mesh_brick (+Y faces of layer `y`, 0..31). `voxels` and `above` hold 32 x 32 states, X fastest.
void mesh_lid(const u16* voxels, const u16* above, u32 y, const u64* glass, std::vector<mesh::Quad>* out);

class WorldMeshes {
  public:
    static constexpr u32 kChunksPerFrame = 64;
    static constexpr u32 kLightPerFrame = 54; // two edited chunks in different places

    void shutdown(const Gpu& gpu);
    // `all`: mesh everything now, however long it takes (pictures).
    void update(const Gpu& gpu, const WorldScene& scene, IVec3 eye_chunk, bool all, jobs::Pool& pool,
                u64 frame, u64 completed);
    // Fills the draw list of a frame slot. Positions are relative to `anchor`, like `view_proj`.
    // Returns the number of indirect commands.
    u32 cull(const Gpu& gpu, u32 slot, const WorldScene& scene, const Mat4& view_proj, Vec3 eye, bool ortho,
             Vec3 forward, IVec3 anchor, Occlusion& occlusion);
    // The same for shadow map `map` (0..2) of a slot, after cull(): what stands in the way of the light that
    // goes along `forward`. Solid cubes first, then what has holes. `holes`: leaves have some.
    struct Casters {
        u32 solid = 0, all = 0; // commands
    };
    static constexpr u32 kShadowMaps = 3;
    Casters casters(const Gpu& gpu, u32 slot, u32 map, const Mat4& view_proj, Vec3 forward, IVec3 anchor,
                    bool holes);
    VkBuffer caster_commands(u32 slot, u32 map) const { return m_caster_slots[slot][map].commands.buffer; }
    VkDeviceAddress caster_items(u32 slot, u32 map) const { return m_caster_slots[slot][map].items.address; }
    VkBuffer commands(u32 slot) const { return m_slots[slot].commands.buffer; }
    VkDeviceAddress items(u32 slot) const { return m_slots[slot].items.address; }
    VkDeviceAddress states() const { return m_states.address; }
    VkDeviceAddress quads() const { return m_quads.address; }
    VkDeviceAddress texels() const { return m_texels.address; }
    // The light of a chunk for shaders (world.slang, light_bits): an address, or one value everywhere.
    void light_of(IVec3 chunk, u64* address, u32* value) const;
    u32 texture_size() const { return m_texture_size; }
    const WorldStats& stats() const { return m_stats; }
    // For the far land: the average colours of voxels; which chunks are meshed, and a number that
    // changes when others are.
    const FarColors& far_colors() const { return m_far_colors; }
    // How many of the draws cull() has made are solid cubes; they come first.
    u32 solid_draws() const { return m_solid_draws; }
    // Fluids are the last ones, from this one on, the farthest first.
    u32 fluid_draws() const { return m_fluid_draws; }
    // The average colour of a state from above, sRGB.
    u32 color_of(u32 state) const { return state < m_far_colors.size() ? m_far_colors[state][0] : 0; }
    bool meshed(IVec3 chunk) const { return m_chunks.contains(voxel::brick_key(chunk)); }
    template <typename F> void each_chunk(F&& f) const {
        for (const auto& [key, e] : m_chunks) {
            f(voxel::brick_from_key(key));
        }
    }
    u64 revision() const { return m_revision; }
    // After cull(): there is a way for the eye out of the loaded chunks. False: deep in a cave.
    bool sees_beyond() const { return m_sees_beyond; }

  private:
    struct Range {
        u32 page = 0, base = 0, words = 0; // words = 0: nothing to draw
    };
    struct Entry {
        IVec3 chunk{};
        Range range;
        // Faces of solid cubes, of leaves (more picture than holes) and of glass.
        u32 face_start[3][6] = {}, face_count[3][6] = {};
        Range lid;
        u32 lid_quads = 0;
        Range models;
        u32 model_quads = 0;
        // Faces of block models by WorldQuad::side, askew ones, plants.
        u32 model_start[8] = {};
        Range fluid;
        u32 fluid_quads = 0;
        u32 plant_quads = 0; // the last ones of them: left out far away
        Range light;
        u16 light_value = 15; // everywhere, without a range
        bool lit = false;
        u64 seen = 0;                                      // the last frame whose walk reached it
        u8 open[6] = {0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F}; // mesh::find_passages
        bool drawn() const {
            return range.words != 0 || model_quads != 0 || lid_quads != 0 || fluid_quads != 0;
        }
    };
    struct Page {
        HostBuffer buffer;
        RangeAllocator alloc;
        u32 dirty_lo = ~0u, dirty_hi = 0;
    };
    struct Item { // shaders/world.slang
        i32 origin[3];
        u32 kind; // 0 cubes, 1 lid, 2 block models, 3 fluids
        u64 data;
        u64 light; // 0: light_value everywhere
        u32 light_value;
        u32 pad[3];
    };
    struct Job {
        IVec3 chunk;
        u64 key;
        const voxel::Brick* around[27];
        u8 open[6];
        u32 face_start[3][6], face_count[3][6]; // see Entry
        u32 model_start[8];
    };
    struct LidJob {
        u64 key;
        const voxel::Brick* brick;
        const voxel::Brick* above; // of the next chunk when the layer is the top one
        std::vector<mesh::Quad> quads;
    };
    // Per column of a chunk: height above the highest voxel that holds light back, 0: none.
    struct Roof {
        IVec3 chunk{};
        u8 top[1024];
    };
    struct LightJob {
        u64 key;
        IVec3 chunk;
        const voxel::Brick* around[27];
        std::vector<u32> words;
        u16 value = 0;
    };
    struct LightWork {
        world::LightScratch scratch;
        i32 roof[4096];
        u16 out[world::kLightSide * world::kLightSide * world::kLightSide];
    };
    struct Slot {
        HostBuffer items, commands;
    };
    // A chunk that is meshed or lit in the background. It holds the voxels as they were: a chunk copies
    // shared data before it is written. Only the main thread starts, takes and releases one.
    struct Flight {
        const WorldMeshes* self = nullptr;
        u64 handle = 0;
        bool stale = false; // done anew meanwhile
        std::shared_ptr<const world::ChannelData> held[27];
    };
    struct MeshFlight : Flight {
        Job job{};
        mesh::Scratch scratch;
        mesh::BrickMesh mesh;
        std::vector<mesh::Quad> details, plants, fluids;
    };
    struct LightFlight : Flight {
        LightJob job{};
        LightWork work;
    };

    void clear(u64 frame);
    void free_range(Range* r, u64 frame);
    bool store(const Gpu& gpu, const u32* head, u32 head_words, const std::vector<mesh::Quad>& quads,
               Range* out);
    bool load_looks(const Gpu& gpu, const WorldScene& scene, u64 frame);
    void mesh_batch(const Gpu& gpu, const WorldScene& scene, jobs::Pool& pool, u64 frame);
    void update_roofs(const WorldScene& scene, jobs::Pool& pool);
    void update_light(const Gpu& gpu, const WorldScene& scene, IVec3 eye, bool all, jobs::Pool& pool,
                      u64 frame, u64 budget);
    void roof_over(IVec3 chunk, i32* roof) const;
    void light_chunk(LightJob& job, LightWork& work) const;
    void mesh_chunk(Job& job, mesh::Scratch* s, mesh::BrickMesh* out, std::vector<mesh::Quad>* details,
                    std::vector<mesh::Quad>* plants, std::vector<mesh::Quad>* fluids) const;
    void sort_faces(mesh::BrickMesh* m, std::vector<mesh::Quad>* clear, Job* job) const;
    void take_mesh(const Gpu& gpu, const Job& job, const mesh::BrickMesh& r,
                   const std::vector<mesh::Quad>& details, usize plants,
                   const std::vector<mesh::Quad>& fluids, u64 frame);
    void take_light(const Gpu& gpu, const LightJob& job, u64 frame);
    // Background work: takes what is finished; waits for all and forgets it.
    void land(const Gpu& gpu, bool cut, jobs::Pool& pool, u64 frame);
    void drop_flights();
    void start_meshes(const world::VoxelWorld& w, jobs::Pool& pool, u64 until);
    void start_lights(const world::VoxelWorld& w, const std::vector<u64>& order, jobs::Pool& pool, usize most,
                      u64 until);
    void take_ready(const world::VoxelWorld& w, IVec3 eye, u64 now, bool all);
    void build_grid();
    void put_in_grid(IVec3 chunk, Entry* e);
    void walk(const Vec4 (&planes)[5], IVec3 eye, IVec3 anchor);
    void take_nearest(const std::unordered_set<u64>& from, IVec3 eye, usize want);
    void update_lids(const Gpu& gpu, const WorldScene& scene, jobs::Pool& pool, u64 frame);

    std::vector<std::unique_ptr<Page>> m_pages;
    std::unordered_map<u64, Entry> m_chunks; // every chunk that has been meshed
    std::unordered_set<u64> m_urgent;        // edited: before everything else
    // New chunks and those next to them. Every chunk that arrives changes 26 others: they are meshed when
    // all their neighbours are there, or when nothing has come for a while (the edge of the world).
    struct Wait {
        u64 since = 0; // ns
        bool counted = false, complete = false;
    };
    std::unordered_map<u64, Wait> m_waiting;
    u64 m_last_update = 0; // ns
    // The chunks as a box, for walking from one to the next.
    // Kept up to date chunk by chunk, made anew only when one lies outside.
    std::vector<Entry*> m_grid;
    IVec3 m_grid_low{}, m_grid_size{};
    bool m_grid_old = true;
    u64 m_counted_revision = ~0ull; // of the numbers in m_stats
    u64 m_frame = 0;
    std::vector<u8> m_entered; // by grid cell: faces that sight comes in through
    std::vector<u32> m_walk;
    std::vector<const Entry*> m_seen; // nearest first
    bool m_sees_beyond = true;
    std::unordered_set<u64> m_lid_changed;
    std::unordered_set<u64> m_dark_urgent, m_dark;
    std::unordered_map<u64, std::unique_ptr<Roof>> m_roofs; // of loaded chunks that hold light back
    i32 m_top_y = 0, m_bottom_y = 0;                        // chunks that were ever loaded
    bool m_cut = false;
    i32 m_cut_y = 0;
    const world::VoxelWorld* m_world = nullptr;
    u32 m_epoch = 0;
    bool m_full = false; // no GPU memory left: said once
    u32 m_solid_draws = 0, m_fluid_draws = 0;
    std::vector<FluidLook> m_fluids; // by state
    bool m_has_fluids = false;
    std::vector<u64> m_thin; // see-through states that are mostly holes: glass, not leaves
    FarColors m_far_colors;
    u64 m_revision = 0;

    HostBuffer m_states, m_texels, m_quads;
    struct Retired {
        HostBuffer buffer;
        u64 frame;
    };
    std::vector<Retired> m_retired;
    u32 m_texture_size = 16;
    std::vector<u64> m_glass, m_model;
    std::vector<world::LightTraits> m_traits;
    const blocks::WorldBlocks* m_blocks = nullptr;
    Slot m_slots[2]; // kFramesInFlight
    Slot m_caster_slots[2][kShadowMaps];
    WorldStats m_stats;

    // Reused between frames.
    std::vector<world::VoxelWorld::ChunkChange> m_changed;
    std::vector<u64> m_order, m_ready, m_wanted, m_unseen;
    std::vector<Job> m_jobs;
    std::vector<LidJob> m_lids;
    std::vector<std::unique_ptr<mesh::BrickMesh>> m_results;
    std::vector<std::unique_ptr<mesh::Scratch>> m_scratch;
    std::vector<std::vector<mesh::Quad>> m_details, m_plants, m_fluid_quads; // by job
    std::vector<u64> m_plant;                                                // bit per state: kLookPlant
    std::vector<Item> m_items;
    std::vector<VkDrawIndexedIndirectCommand> m_commands;
    std::vector<const Entry*> m_casting;
    std::vector<LightJob> m_light_jobs;
    std::unordered_map<u64, std::unique_ptr<MeshFlight>> m_mesh_flights; // by chunk
    std::unordered_map<u64, std::unique_ptr<LightFlight>> m_light_flights;
    std::vector<std::unique_ptr<MeshFlight>> m_free_meshes;
    std::vector<std::unique_ptr<LightFlight>> m_free_lights;
    jobs::Pool* m_flight_pool = nullptr;
    std::vector<std::unique_ptr<LightWork>> m_light_work;
};

} // namespace vf::render
