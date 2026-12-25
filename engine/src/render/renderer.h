#pragma once

#include "core/math.h"
#include "core/types.h"
#include "model/image.h"
#include "model/rig.h"
#include "render/air_draw.h"
#include "render/buffer.h"
#include "render/camera.h"
#include "render/entity_meshes.h"
#include "render/gpu.h"
#include "render/lighting.h"
#include "render/model_meshes.h"
#include "render/particle_draw.h"
#include "render/world_meshes.h"

#include <string>
#include <vector>

namespace vf::platform {
struct Window;
}
namespace vf::jobs {
class Pool;
}
namespace vf::model {
struct Model;
struct PaletteEntry;
} // namespace vf::model

// The renderer of the editor viewport (phase 3, E1; docs/architecture/05-rendering.md,
// 11-voxel-editor.md). In E1 it records and submits on the main thread (ADR-033); the render
// thread with a frame snapshot comes with the world renderer. The same scene goes to the window
// (swapchain) or to an offscreen image (view.screenshot, also headless).
namespace vf::render {

constexpr u32 kFramesInFlight = 2;

// material:8 | roughness:8 | emission * 256:16, as the shaders read it.
u32 pack_material(const model::PaletteEntry& e);

// A part drawn once: where its pose puts it (Scene::instances).
struct PartInstance {
    u32 part = 0;
    model::Affine transform; // model space at rest -> posed
    bool ghost = false;      // onion skin: flat, see-through, in the tint
    f32 tint[4] = {1, 1, 1, 1};
};

// A reference picture hanging in the model's space.
struct Picture {
    u32 key = 0;                           // another key: other pixels
    const model::Image* image = nullptr;   // valid during the call
    model::Vec3 corner{}, right{}, down{}; // top-left corner and the two sides
    f32 opacity = 1;
};

// What to draw. The model's meshes are brought up to date by the call (changed bricks only).
struct Scene {
    OrbitCamera camera;
    model::Model* model = nullptr; // nullptr: background and grid only
    u32 doc = 0;                   // document id: a different id drops the cached meshes
    bool grid = true;
    bool ao = true;
    bool xray = false; // the model drawn see-through, without depth (selections show behind it)
    bool clip = false; // show only voxels in [clip_min, clip_max] (model coordinates)
    IVec3 clip_min{}, clip_max{};
    f32 background_top[3] = {0.24f, 0.24f, 0.26f}; // sRGB
    f32 background_bottom[3] = {0.11f, 0.11f, 0.12f};
    // The part of the target the 3D view occupies (pixels; w = 0: all of it). The editor puts the
    // viewport into the central area of its docked panels; the background still fills everything.
    i32 rect_x = 0, rect_y = 0;
    u32 rect_w = 0, rect_h = 0;
    // The selection, tinted over the model: a mask volume (value 1 = selected) in the coordinates of
    // a part, drawn with that part's offset. selection_key changes when the mask belongs to another
    // part or model (drops its cached meshes); 0 = no selection.
    voxel::Volume* selection = nullptr;
    IVec3 selection_offset{};
    u32 selection_key = 0;
    std::vector<PartInstance> instances; // the parts to draw; ghosts after the others
    std::vector<Picture> pictures;
    Lighting light;
    EntityScene entities;     // of the world
    ParticleScene particles;  // too
    AirScene air;             // too: weather and carried lights
    WorldScene world;         // shown when `world.world` is set, together with `instances`
    bool sky = true;          // behind a model in Shading::Game
    bool transparent = false; // offscreen: no background, the picture keeps alpha
};

// Drawn over the scene in the same frame (the editor interface): `record` gets the command buffer
// inside a dynamic rendering pass on the colour target (load, no depth).
struct Overlay {
    void (*record)(VkCommandBuffer cmd, void* user) = nullptr;
    void* user = nullptr;
};

struct FrameStats {
    u64 frames = 0;      // frames drawn (window and offscreen)
    f64 cpu_ms = 0;      // last frame: CPU time to update meshes and record
    f64 gpu_ms = 0;      // last completed frame: GPU time (timestamps), 0 if unsupported
    u32 draws = 0;       // last frame: draw calls of the model
    u64 quads_drawn = 0; // last frame: quads in those draws (after face-group culling)
    MeshStats mesh;      // the model's meshes
    WorldStats world;
    FarStats far;
    u32 occlusion_asked = 0, occlusion_hid = 0; // chunks and tiles
    u32 shadow_maps = 0;                        // of the sun, in use
    EntityStats entities;
};

class Renderer {
  public:
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer() { shutdown(); }

    // A window with a swapchain (vsync). `pool` meshes changed bricks.
    bool init_window(platform::Window* window, jobs::Pool* pool, bool validation, std::string* error);
    // No window (headless): offscreen rendering only (screenshots).
    bool init_offscreen(jobs::Pool* pool, bool validation, std::string* error);
    void shutdown();

    // Draws and presents one frame. Returns false if nothing was drawn (minimised window).
    // With `capture_rgba`, the presented image (scene and overlay) is also read back as RGBA8,
    // width() x height(), top row first; the call then waits for the GPU.
    bool frame(Scene& scene, const Overlay* overlay = nullptr, std::vector<u8>* capture_rgba = nullptr);
    // Renders the scene into a width × height image and reads it back as RGBA8 (sRGB), top row first.
    bool render_offscreen(Scene& scene, u32 width, u32 height, std::vector<u8>* rgba, std::string* error,
                          const Overlay* overlay = nullptr);
    bool lost() const { return m_lost; } // the driver gave the card up: nothing can be drawn any more
    void prefer_gpu(std::string_view name) { m_gpu_name = name; } // before init_*
    void set_vsync(bool on) {
        m_swapchain_dirty |= on != m_vsync;
        m_vsync = on;
    }
    // The world in the window is drawn this much smaller (0.25..1) and stretched; overlays are not.
    void set_scale(f32 scale) { m_scale = scale; }
    // The window changed size: the swapchain is rebuilt before the next frame.
    void resized() { m_swapchain_dirty = true; }

    bool ready() const { return m_gpu.ready(); }
    const GpuInfo& info() const { return m_gpu.info(); }
    const FrameStats& stats() const { return m_stats; }
    // Intervals between presented frames (window only): the last kIntervals, in ms.
    static constexpr u32 kIntervals = 256;
    u32 interval_count() const { return m_interval_count < kIntervals ? m_interval_count : kIntervals; }
    const f32* intervals() const { return m_intervals; }
    u32 width() const { return m_extent.width; }
    u32 height() const { return m_extent.height; }
    // For UI backends (Dear ImGui): the device and the swapchain format and image count.
    const Gpu& gpu() const { return m_gpu; }
    VkFormat color_format() const { return m_color_format; }
    u32 image_count() const { return static_cast<u32>(m_images.size()); }

  private:
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkExtent2D extent{};
    };
    struct ModelPass;
    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence done = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        HostBuffer frame_data; // FrameData of this slot
        HostBuffer world_data; // WorldFrame of this slot
        HostBuffer palette;    // RGBA8 per palette index, then the materials
        HostBuffer instances;  // InstanceData per instance (0: at rest), then PictureData
        u64 palette_hash = 0;
        u64 frame_index = 0; // frame last recorded in this slot
        bool timed = false;  // has timestamps to read
    };

    bool init_common(std::string* error);
    bool create_swapchain(std::string* error);
    void destroy_swapchain();
    bool create_image(Image* img, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage,
                      VkImageAspectFlags aspect, std::string* error);
    void destroy_image(Image* img);
    bool create_frames(std::string* error);
    bool create_pipelines(std::string* error);
    void destroy_pipelines();
    bool ensure_readback(usize bytes, std::string* error);
    void read_rgba(usize bytes, std::vector<u8>* rgba, bool alpha = false); // from m_readback, BGRA -> RGBA
    // Waits for the slot's previous use, then begins its command buffer.
    Frame& begin_slot();
    bool upload_pictures(const Scene& scene, u64 frame, u64 completed);
    bool ensure_shadow(std::string* error);
    bool ensure_shadow_image(std::string* error);
    bool ensure_glow(VkExtent2D extent, std::string* error);
    void draw_part(VkCommandBuffer cmd, const ModelPass& pass, const ModelMeshes& meshes, u32 part,
                   usize index, const model::Affine& m);
    void draw_model(VkCommandBuffer cmd, const ModelPass& pass, const Scene& scene, VkPipeline pipeline,
                    bool ghosts = false);
    void record_shadow(VkCommandBuffer cmd, const ModelPass& pass, const Scene& scene);
    // Shadows of the sun in the world (ADR-083): says which maps to draw in this frame.
    void place_cascades(const Scene& scene, Vec3 eye, IVec3 anchor, Vec3 to_light, u32 slot, bool offscreen);
    void record_cascades(VkCommandBuffer cmd, const Frame& f, u32 slot);
    void record_glow(VkCommandBuffer cmd, const ModelPass& pass, const Scene& scene, VkExtent2D size);
    void record_overlay(Frame& f, const Overlay& overlay, VkImage color, VkImageView view, VkExtent2D extent);
    void record_scene(Frame& f, Scene& scene, VkImage color, VkImageView color_view, const Image& depth,
                      VkExtent2D extent, bool offscreen);

    platform::Window* m_window = nullptr;
    jobs::Pool* m_pool = nullptr;
    Gpu m_gpu;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkFormat m_color_format = VK_FORMAT_B8G8R8A8_SRGB; // swapchain format, also used offscreen
    static constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkExtent2D m_extent{};
    std::vector<VkImage> m_images;
    std::vector<VkImageView> m_views;
    std::vector<VkSemaphore> m_render_done; // per swapchain image: present waits on it
    Image m_depth;
    bool m_swapchain_dirty = false;

    std::string m_gpu_name;
    bool m_lost = false;
    bool m_vsync = true;
    f32 m_scale = 1.0f;
    Image m_low_color, m_low_depth; // of the scaled world

    Image m_off_color, m_off_depth; // offscreen target, kept between screenshots
    [[nodiscard]] bool ensure_target(Image* color, Image* depth, VkExtent2D extent, std::string* error);
    HostBuffer m_readback;

    Frame m_frames[kFramesInFlight];
    u64 m_frame_count = 0; // frames recorded
    VkQueryPool m_timestamps = VK_NULL_HANDLE;
    VkPhysicalDeviceLimits m_limits{};
    f32 m_timestamp_period = 0; // ns per tick; 0 = no timestamps

    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_bg_pipeline = VK_NULL_HANDLE;
    VkPipeline m_model_pipeline = VK_NULL_HANDLE;
    VkPipeline m_grid_pipeline = VK_NULL_HANDLE;
    VkPipeline m_select_pipeline = VK_NULL_HANDLE;
    VkPipeline m_xray_pipeline = VK_NULL_HANDLE;
    VkPipeline m_ghost_pipeline = VK_NULL_HANDLE;
    VkPipeline m_reference_pipeline = VK_NULL_HANDLE;
    // Studio and Sun shading (E5): made with the others, their images on first use.
    VkPipeline m_studio_pipeline = VK_NULL_HANDLE;
    VkPipeline m_glass_pipeline = VK_NULL_HANDLE;
    VkPipeline m_floor_pipeline = VK_NULL_HANDLE;
    VkPipeline m_shadow_pipeline = VK_NULL_HANDLE;
    VkPipeline m_glow_pipeline = VK_NULL_HANDLE; // the glowing voxels
    VkPipeline m_glow_add_pipeline = VK_NULL_HANDLE;
    VkPipeline m_blur_pipeline = VK_NULL_HANDLE; // compute
    Image m_shadow;
    HostBuffer m_shadow_buffer; // the shadow map as the shaders read it (no descriptors)
    struct Cascade {
        Mat4 to_map; // from metres relative to `anchor`
        IVec3 anchor{};
        Vec3 eye{}; // relative to it
        bool valid = false, draw = false;
        WorldMeshes::Casters casters;
    };
    Cascade m_cascades[WorldMeshes::kShadowMaps];
    u32 m_cascade_count = 0; // of this frame
    u32 m_cascade_room = 0;  // maps that the buffer holds
    u32 m_cascade_epoch = 0;
    bool m_cascade_failed = false; // no memory: said once
    Vec3 m_cascade_sun{};
    HostBuffer m_cascade_buffer;
    VkPipeline m_cast_pipeline = VK_NULL_HANDLE, m_cast_holes_pipeline = VK_NULL_HANDLE,
               m_cast_entity_pipeline = VK_NULL_HANDLE;
    Image m_glow, m_glow_depth; // a quarter of the view; grow only
    HostBuffer m_glow_buffer[2];

    struct Pixels { // of a reference picture
        u32 key = 0;
        HostBuffer buffer;
        u64 used = 0; // last frame that drew it
    };
    std::vector<Pixels> m_pixels;

    VkPipeline m_world_pipeline = VK_NULL_HANDLE;
    VkPipeline m_solid_pipeline = VK_NULL_HANDLE;
    VkPipeline m_fluid_pipeline = VK_NULL_HANDLE;
    VkPipeline m_sky_pipeline = VK_NULL_HANDLE;
    EntityMeshes::Pipelines m_entity_pipelines;
    EntityMeshes m_entities;
    ParticleDraw m_particles;
    AirDraw m_air;
    VkPipeline m_drop_pipeline = VK_NULL_HANDLE;
    VkPipeline m_particle_pipeline = VK_NULL_HANDLE;
    WorldMeshes m_world;
    FarLand m_far;
    Occlusion m_occlusion;
    VkPipeline m_hull_pipeline = VK_NULL_HANDLE;
    HostBuffer m_quad_indices; // 0 1 2 0 2 3, 4 5 6 ...: quads with four corners
    VkPipeline m_far_pipeline = VK_NULL_HANDLE;
    ModelMeshes m_meshes;
    ModelMeshes m_selection_meshes; // the selection mask (Scene::selection)
    FrameStats m_stats;
    f32 m_intervals[kIntervals] = {};
    u32 m_interval_count = 0;
    u64 m_last_present_ns = 0;
};

} // namespace vf::render
