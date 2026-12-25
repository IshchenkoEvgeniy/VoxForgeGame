#include "render/renderer.h"

#include "core/log.h"
#include "model/model.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "render/sky.h"
#include "render/world_textures.h"
#include "shaders/background.spv.h"
#include "shaders/blur.spv.h"
#include "shaders/entity.spv.h"
#include "shaders/glow.spv.h"
#include "shaders/grid.spv.h"
#include "shaders/model.spv.h"
#include "shaders/reference.spv.h"
#include "shaders/world.spv.h"

#include <VkBootstrap.h>
#include <cmath>
#include <cstring>
#include <format>

namespace vf::render {
namespace {

constexpr u32 kPaletteEntries = 65536;
constexpr u32 kMaxOffscreenSize = 8192;

// Keep in sync with engine/shaders/common.slang (FrameData): every member 16-byte aligned.
struct FrameData {
    f32 view_proj[16];
    f32 inv_view_proj[16];
    f32 eye[4];
    f32 light_dir[4];
    i32 clip_min[4];
    i32 clip_max[4];
    f32 viewport[4];
    u32 options[4];
    f32 light_view_proj[16];
    f32 camera_forward[4];
    f32 lighting[4];
    u64 shadow_map;
    u32 shadow[2];
};
static_assert(sizeof(FrameData) % 16 == 0);
// A frame slot keeps two of them: the camera's and, for the shadow map, the light's.
constexpr usize kLightFrame = (sizeof(FrameData) + 255) & ~usize{255};
// engine/shaders/model.slang (Push).
struct ModelPush {
    i32 origin_base[4];
    u64 frame, arena, palette, instance;
};
static_assert(sizeof(ModelPush) == 48);
struct InstanceData {
    f32 rows[3][4];
    f32 tint[4];
};
// engine/shaders/reference.slang.
struct PictureData {
    f32 corner[4], right[4], down[4];
    i32 size[2];
    f32 opacity, pad;
};
static_assert(sizeof(InstanceData) == 64 && sizeof(PictureData) == 64);
struct PicturePush {
    u64 frame, pixels, picture;
};
struct BlurPush { // blur.slang
    u64 source, target;
    u32 size[2];
    i32 axis[2];
    f32 sigma;
};
struct WorldFrame { // world.slang
    f32 view_proj[16];
    f32 inv_view_proj[16];
    f32 eye[4], forward[4], light[4];
    i32 anchor[4];
    f32 fog[4];
    u32 options[4];
    i32 mark[4];
    f32 cracks[4];
    f32 fluid[4];
    f32 to_sun[4], direct[4], below[4], above[4], ground[4], horizon[4], zenith[4], dusk[4]; // render/sky.h
    u64 items, states, texels, quads;
    u64 shadow_map, shadow_pad;
    f32 shadow_proj[WorldMeshes::kShadowMaps][16];
    f32 shadow[4];
    u32 shadow_size[4];
    f32 weather[4], ground_look[4], wind[4]; // render/air_draw.h
    u64 air, air_pad;
};
// A frame slot keeps the camera's and one for every shadow map.
constexpr usize kWorldFrameStep = (sizeof(WorldFrame) + 255) & ~usize{255};
constexpr f32 kCascadeReach[WorldMeshes::kShadowMaps] = {24, 72, 200}; // metres around the eye
struct GlowPush {                                                      // glow.slang
    u64 source;
    u32 size[2];
    f32 origin[2], extent[2];
};
static_assert(sizeof(BlurPush) <= 48 && sizeof(GlowPush) == 32);
constexpr u32 kPushBytes = 48;
constexpr VkShaderStageFlags kStages =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
constexpr u32 kShadowSize = 2048;
constexpr u32 kGlowScale = 4;
constexpr VkFormat kGlowFormat = VK_FORMAT_R32G32B32A32_SFLOAT;

f32 srgb_to_linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

f32 linear_to_srgb(f32 c) {
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

VkShaderModule make_module(VkDevice dev, const unsigned char* code, usize size) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = size;
    ci.pCode = reinterpret_cast<const u32*>(code); // the embedded arrays are alignas(4)
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, nullptr, &m);
    return m;
}

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from,
                   VkImageLayout to, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                   VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

struct PipelineDesc {
    VkShaderModule module;
    bool depth_test = false, depth_write = false, blend = false, cull = false;
    const char* fragment = "fs_main";
    bool depth_equal = false; // equal or nearer, pulled towards the camera (overlays on the model)
    VkFormat color = VK_FORMAT_UNDEFINED; // undefined: the target's format
    bool no_color = false;                // depth only
    bool add = false;                     // with blend: added, not mixed
    const char* vertex = "vs_main";
    bool keep_color = false; // draws nothing: only for queries
};

} // namespace

// model.slang, surface().
u32 pack_material(const model::PaletteEntry& e) {
    const f32 emission = std::clamp(e.emission, 0.0f, 255.0f) * 256.0f;
    const f32 roughness = std::clamp(e.roughness, 0.0f, 1.0f) * 255.0f;
    return static_cast<u32>(e.material) | static_cast<u32>(roughness + 0.5f) << 8 |
           static_cast<u32>(emission + 0.5f) << 16;
}

namespace {

u64 palette_hash(const model::Model& m) {
    u64 h = 0xcbf29ce484222325ull ^ m.palette.size();
    for (const model::PaletteEntry& e : m.palette) {
        h = (h ^ (u64{e.r} | u64{e.g} << 8 | u64{e.b} << 16 | u64{e.a} << 24)) * 0x100000001b3ull;
        h = (h ^ pack_material(e)) * 0x100000001b3ull;
    }
    return h;
}

} // namespace

// ---- setup ----

bool Renderer::init_window(platform::Window* window, jobs::Pool* pool, bool validation, std::string* error) {
    m_window = window;
    m_pool = pool;
    std::vector<const char*> extensions;
    if (!platform::window_vulkan_extensions(&extensions, error) ||
        !m_gpu.create_instance(extensions, validation, error)) {
        return false;
    }
    u64 surface = 0;
    if (!platform::window_vulkan_surface(window, m_gpu.instance(), &surface, error)) {
        return false;
    }
    m_surface = reinterpret_cast<VkSurfaceKHR>(surface);
    if (!m_gpu.create_device(m_surface, m_gpu_name, error)) {
        return false;
    }
    // The swapchain decides the colour format; pipelines are built for it.
    return create_swapchain(error) && init_common(error);
}

bool Renderer::init_offscreen(jobs::Pool* pool, bool validation, std::string* error) {
    m_pool = pool;
    return m_gpu.create_instance({}, validation, error) &&
           m_gpu.create_device(VK_NULL_HANDLE, m_gpu_name, error) && init_common(error);
}

bool Renderer::init_common(std::string* error) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(m_gpu.physical(), &props);
    m_limits = props.limits;
    if (props.limits.timestampComputeAndGraphics && props.limits.timestampPeriod > 0) {
        m_timestamp_period = props.limits.timestampPeriod;
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = kFramesInFlight * 2;
        if (vkCreateQueryPool(m_gpu.device(), &qi, nullptr, &m_timestamps) != VK_SUCCESS) {
            m_timestamp_period = 0;
        }
    }
    if (!m_occlusion.init(m_gpu, error)) {
        return false;
    }
    if (!m_quad_indices.create(m_gpu, usize{kMostQuads} * 6 * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, error)) {
        return false;
    }
    u32* index = reinterpret_cast<u32*>(m_quad_indices.mapped);
    for (u32 q = 0; q < kMostQuads; ++q) {
        for (const u32 corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
            *index++ = q * 4 + corner;
        }
    }
    m_quad_indices.flush(m_gpu, 0, m_quad_indices.size);
    return create_frames(error) && create_pipelines(error) && m_meshes.init(m_gpu, error) &&
           m_selection_meshes.init(m_gpu, error);
}

bool Renderer::create_image(Image* img, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage,
                            VkImageAspectFlags aspect, std::string* error) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent = {extent.width, extent.height, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkResult r = vmaCreateImage(m_gpu.allocator(), &ii, &ai, &img->image, &img->allocation, nullptr);
    if (r == VK_SUCCESS) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img->image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        r = vkCreateImageView(m_gpu.device(), &vi, nullptr, &img->view);
    }
    if (r != VK_SUCCESS) {
        *error =
            std::format("cannot create a {}x{} image: {}", extent.width, extent.height, vk_result_name(r));
        destroy_image(img);
        return false;
    }
    img->extent = extent;
    return true;
}

void Renderer::destroy_image(Image* img) {
    if (img->view != VK_NULL_HANDLE) {
        vkDestroyImageView(m_gpu.device(), img->view, nullptr);
    }
    if (img->image != VK_NULL_HANDLE) {
        vmaDestroyImage(m_gpu.allocator(), img->image, img->allocation);
    }
    *img = Image{};
}

bool Renderer::create_swapchain(std::string* error) {
    int w = 0, h = 0;
    platform::window_pixel_size(m_window, &w, &h);
    if (w <= 0 || h <= 0) {
        return true; // minimised: created when the window comes back
    }
    vkb::SwapchainBuilder builder(m_gpu.physical(), m_gpu.device(), m_surface, m_gpu.queue_family(),
                                  m_gpu.queue_family());
    builder.set_desired_format({VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        .add_fallback_format({VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        .set_desired_present_mode(m_vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_IMMEDIATE_KHR)
        .add_fallback_present_mode(m_vsync ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR)
        .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR) // always there
        .set_desired_extent(static_cast<u32>(w), static_cast<u32>(h))
        .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        .set_old_swapchain(m_swapchain);
    auto sc = builder.build();
    if (!sc) {
        *error = std::format("cannot create the swapchain: {}", sc.error().message());
        return false;
    }
    destroy_swapchain();
    m_swapchain = sc->swapchain;
    m_extent = sc->extent;
    const VkFormat old_format = m_color_format;
    m_color_format = sc->image_format;
    m_images = sc->get_images().value();
    m_views = sc->get_image_views().value();
    m_render_done.resize(m_images.size());
    for (VkSemaphore& s : m_render_done) {
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(m_gpu.device(), &si, nullptr, &s);
    }
    if (!create_image(&m_depth, kDepthFormat, m_extent, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                      VK_IMAGE_ASPECT_DEPTH_BIT, error)) {
        return false;
    }
    m_swapchain_dirty = false;
    if (old_format != m_color_format && m_model_pipeline != VK_NULL_HANDLE) {
        destroy_pipelines();
        destroy_image(&m_off_color); // offscreen images use the same format
        destroy_image(&m_off_depth);
        destroy_image(&m_low_color);
        destroy_image(&m_low_depth);
        return create_pipelines(error);
    }
    return true;
}

void Renderer::destroy_swapchain() {
    const VkDevice dev = m_gpu.device();
    for (VkImageView v : m_views) {
        vkDestroyImageView(dev, v, nullptr);
    }
    for (VkSemaphore s : m_render_done) {
        vkDestroySemaphore(dev, s, nullptr);
    }
    m_views.clear();
    m_images.clear();
    m_render_done.clear();
    destroy_image(&m_depth);
    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(dev, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
}

bool Renderer::create_frames(std::string* error) {
    for (Frame& f : m_frames) {
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex = m_gpu.queue_family();
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkCreateCommandPool(m_gpu.device(), &pi, nullptr, &f.pool) != VK_SUCCESS ||
            (ai.commandPool = f.pool, vkAllocateCommandBuffers(m_gpu.device(), &ai, &f.cmd)) != VK_SUCCESS ||
            vkCreateFence(m_gpu.device(), &fi, nullptr, &f.done) != VK_SUCCESS ||
            vkCreateSemaphore(m_gpu.device(), &si, nullptr, &f.acquired) != VK_SUCCESS) {
            *error = "cannot create frame resources (command pools, fences, semaphores)";
            return false;
        }
        if (!f.frame_data.create(m_gpu, kLightFrame + sizeof(FrameData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                 error) ||
            !f.world_data.create(m_gpu, kWorldFrameStep * (1 + WorldMeshes::kShadowMaps),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error) ||
            !f.palette.create(m_gpu, kPaletteEntries * 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error)) {
            return false;
        }
    }
    return true;
}

bool Renderer::create_pipelines(std::string* error) {
    const VkDevice dev = m_gpu.device();
    if (m_layout == VK_NULL_HANDLE) {
        VkPushConstantRange push{kStages, 0, kPushBytes};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &push;
        if (vkCreatePipelineLayout(dev, &li, nullptr, &m_layout) != VK_SUCCESS) {
            *error = "cannot create the pipeline layout";
            return false;
        }
    }
    auto make = [&](const PipelineDesc& d, VkPipeline* out) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                     nullptr,
                     0,
                     VK_SHADER_STAGE_VERTEX_BIT,
                     d.module,
                     d.vertex,
                     nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                     nullptr,
                     0,
                     VK_SHADER_STAGE_FRAGMENT_BIT,
                     d.module,
                     d.fragment,
                     nullptr};
        VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = d.cull ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; // projection flips Y: the picture stays upright
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = d.depth_test;
        ds.depthWriteEnable = d.depth_write;
        ds.depthCompareOp =
            d.depth_equal ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_GREATER; // reversed Z
        if (d.depth_equal) { // the mask is meshed differently from the model: same planes, other triangles
            rs.depthBiasEnable = VK_TRUE;
            rs.depthBiasConstantFactor = 2.0f; // reversed Z: positive = nearer
            rs.depthBiasSlopeFactor = 1.0f;
        }
        VkPipelineColorBlendAttachmentState att{};
        att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                             VK_COLOR_COMPONENT_A_BIT;
        if (d.blend) {
            att.blendEnable = VK_TRUE;
            att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.colorBlendOp = VK_BLEND_OP_ADD;
            if (d.add) {
                att.srcColorBlendFactor = att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            }
            // Coverage: a picture without a background holds colours multiplied by it.
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        if (d.keep_color) {
            att.colorWriteMask = 0;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = d.no_color ? 0 : 1;
        cb.pAttachments = &att;
        const VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyn.dynamicStateCount = 2;
        dyn.pDynamicStates = dyn_states;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        const VkFormat color = d.color == VK_FORMAT_UNDEFINED ? m_color_format : d.color;
        rendering.colorAttachmentCount = d.no_color ? 0 : 1;
        rendering.pColorAttachmentFormats = &color;
        rendering.depthAttachmentFormat = kDepthFormat;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.pNext = &rendering;
        pi.stageCount = 2;
        pi.pStages = stages;
        pi.pVertexInputState = &vin;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = &ds;
        pi.pColorBlendState = &cb;
        pi.pDynamicState = &dyn;
        pi.layout = m_layout;
        return vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pi, nullptr, out);
    };
    struct Item {
        const unsigned char* code;
        usize size;
        PipelineDesc desc;
        VkPipeline* out;
        const char* name;
    };
    const Item items[] = {
        {shaders::k_background, shaders::k_background_size, {}, &m_bg_pipeline, "background"},
        {shaders::k_model,
         shaders::k_model_size,
         {VK_NULL_HANDLE, true, true, false, true},
         &m_model_pipeline,
         "model"},
        {shaders::k_grid,
         shaders::k_grid_size,
         {VK_NULL_HANDLE, true, false, true, false},
         &m_grid_pipeline,
         "grid"},
        {shaders::k_model,
         shaders::k_model_size,
         {VK_NULL_HANDLE, true, false, true, false, "fs_select", true},
         &m_select_pipeline,
         "selection"},
        {shaders::k_model,
         shaders::k_model_size,
         {VK_NULL_HANDLE, true, false, true, false, "fs_xray", false},
         &m_xray_pipeline,
         "x-ray"},
        {shaders::k_model,
         shaders::k_model_size,
         {VK_NULL_HANDLE, true, false, true, true, "fs_ghost", false},
         &m_ghost_pipeline,
         "onion skin"},
        {shaders::k_reference,
         shaders::k_reference_size,
         {VK_NULL_HANDLE, true, false, true, false},
         &m_reference_pipeline,
         "reference"},
        {shaders::k_model,
         shaders::k_model_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_studio"},
         &m_studio_pipeline,
         "studio"},
        {shaders::k_model,
         shaders::k_model_size,
         {.module = VK_NULL_HANDLE, .depth_test = true, .blend = true, .cull = true, .fragment = "fs_glass"},
         &m_glass_pipeline,
         "glass"},
        {shaders::k_grid,
         shaders::k_grid_size,
         {.module = VK_NULL_HANDLE, .depth_test = true, .blend = true, .fragment = "fs_floor"},
         &m_floor_pipeline,
         "floor"},
        {shaders::k_model,
         shaders::k_model_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_shadow",
          .no_color = true},
         &m_shadow_pipeline,
         "shadow"},
        {shaders::k_model,
         shaders::k_model_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_glow",
          .color = kGlowFormat},
         &m_glow_pipeline,
         "glow"},
        {shaders::k_glow,
         shaders::k_glow_size,
         {.module = VK_NULL_HANDLE, .blend = true, .add = true},
         &m_glow_add_pipeline,
         "glow overlay"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE, .depth_test = true, .depth_write = true, .cull = true},
         &m_world_pipeline,
         "world"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_solid"},
         &m_solid_pipeline,
         "solid blocks"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .blend = true,
          .fragment = "fs_fluid",
          .vertex = "vs_fluid"},
         &m_fluid_pipeline,
         "fluids"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .fragment = "fs_particle",
          .vertex = "vs_particle"},
         &m_particle_pipeline,
         "particles"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .blend = true,
          .fragment = "fs_drop",
          .vertex = "vs_drop"},
         &m_drop_pipeline,
         "rain"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_far",
          .vertex = "vs_far"},
         &m_far_pipeline,
         "far land"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .fragment = "fs_hull",
          .vertex = "vs_hull",
          .keep_color = true},
         &m_hull_pipeline,
         "hulls"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE, .fragment = "fs_sky", .vertex = "vs_sky"},
         &m_sky_pipeline,
         "sky"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_cast",
          .no_color = true},
         &m_cast_pipeline,
         "shadows of blocks"},
        {shaders::k_world,
         shaders::k_world_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_cast_holes",
          .no_color = true},
         &m_cast_holes_pipeline,
         "shadows of leaves"},
        {shaders::k_entity,
         shaders::k_entity_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .depth_write = true,
          .cull = true,
          .fragment = "fs_cast",
          .no_color = true,
          .vertex = "vs_cast"},
         &m_cast_entity_pipeline,
         "shadows of entities"},
        {shaders::k_entity,
         shaders::k_entity_size,
         {.module = VK_NULL_HANDLE, .depth_test = true, .depth_write = true, .cull = true},
         &m_entity_pipelines.models,
         "entity"},
        {shaders::k_entity,
         shaders::k_entity_size,
         {.module = VK_NULL_HANDLE,
          .depth_test = true,
          .blend = true,
          .fragment = "fs_shadow",
          .depth_equal = true,
          .vertex = "vs_shadow"},
         &m_entity_pipelines.shadows,
         "entity shadow"},
    };
    for (const Item& it : items) {
        PipelineDesc d = it.desc;
        d.module = make_module(dev, it.code, it.size);
        if (d.module == VK_NULL_HANDLE) {
            *error = std::format("the {} shader was rejected by the driver", it.name);
            return false;
        }
        const VkResult r = make(d, it.out);
        vkDestroyShaderModule(dev, d.module, nullptr);
        if (r != VK_SUCCESS) {
            *error = std::format("cannot create the {} pipeline: {}", it.name, vk_result_name(r));
            return false;
        }
    }
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = make_module(dev, shaders::k_blur, shaders::k_blur_size);
    ci.stage.pName = "cs_blur";
    ci.layout = m_layout;
    const VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, &m_blur_pipeline);
    vkDestroyShaderModule(dev, ci.stage.module, nullptr);
    if (r != VK_SUCCESS) {
        *error = std::format("cannot create the blur pipeline: {}", vk_result_name(r));
        return false;
    }
    return true;
}

void Renderer::destroy_pipelines() {
    for (VkPipeline* p : {&m_bg_pipeline,
                          &m_model_pipeline,
                          &m_grid_pipeline,
                          &m_select_pipeline,
                          &m_xray_pipeline,
                          &m_ghost_pipeline,
                          &m_reference_pipeline,
                          &m_studio_pipeline,
                          &m_glass_pipeline,
                          &m_floor_pipeline,
                          &m_shadow_pipeline,
                          &m_cast_pipeline,
                          &m_cast_holes_pipeline,
                          &m_cast_entity_pipeline,
                          &m_glow_pipeline,
                          &m_glow_add_pipeline,
                          &m_blur_pipeline,
                          &m_world_pipeline,
                          &m_solid_pipeline,
                          &m_fluid_pipeline,
                          &m_particle_pipeline,
                          &m_drop_pipeline,
                          &m_far_pipeline,
                          &m_hull_pipeline,
                          &m_sky_pipeline,
                          &m_entity_pipelines.models,
                          &m_entity_pipelines.shadows}) {
        if (*p != VK_NULL_HANDLE) {
            vkDestroyPipeline(m_gpu.device(), *p, nullptr);
            *p = VK_NULL_HANDLE;
        }
    }
}

// ---- frames ----

Renderer::Frame& Renderer::begin_slot() {
    // The slot of frame N was last used by frame N - kFramesInFlight: wait for it.
    const u32 slot = static_cast<u32>((m_frame_count + 1) % kFramesInFlight);
    Frame& f = m_frames[slot];
    vkWaitForFences(m_gpu.device(), 1, &f.done, VK_TRUE, UINT64_MAX);
    if (f.timed && m_timestamps != VK_NULL_HANDLE) {
        u64 ticks[2] = {};
        if (vkGetQueryPoolResults(m_gpu.device(), m_timestamps, slot * 2, 2, sizeof(ticks), ticks,
                                  sizeof(u64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            m_stats.gpu_ms = static_cast<f64>(ticks[1] - ticks[0]) * m_timestamp_period / 1e6;
        }
        f.timed = false;
    }
    return f;
}

// Pixels of the pictures shown now; those unused for a while are dropped once the GPU is done.
bool Renderer::upload_pictures(const Scene& scene, u64 frame, u64 completed) {
    for (usize i = 0; i < m_pixels.size();) {
        const bool shown = std::any_of(scene.pictures.begin(), scene.pictures.end(),
                                       [&](const Picture& p) { return p.key == m_pixels[i].key; });
        if (!shown && m_pixels[i].used <= completed) {
            m_pixels[i].buffer.destroy(m_gpu);
            m_pixels.erase(m_pixels.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            m_pixels[i].used = shown ? frame : m_pixels[i].used;
            ++i;
        }
    }
    for (const Picture& p : scene.pictures) {
        if (std::any_of(m_pixels.begin(), m_pixels.end(), [&](const Pixels& x) { return x.key == p.key; })) {
            continue;
        }
        Pixels x;
        x.key = p.key;
        x.used = frame;
        std::string error;
        const usize bytes = p.image->pixels.size() * 4;
        if (!x.buffer.create(m_gpu, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
            VF_WARN("render", "reference picture: {}", error);
            return false;
        }
        std::memcpy(x.buffer.mapped, p.image->pixels.data(), bytes);
        x.buffer.flush(m_gpu, 0, bytes);
        m_pixels.push_back(x);
    }
    return true;
}

// ---- lit shading: shadow map and glow (E5) ----

bool Renderer::ensure_shadow(std::string* error) {
    if (m_shadow_buffer.buffer != VK_NULL_HANDLE) {
        return true;
    }
    return ensure_shadow_image(error) &&
           m_shadow_buffer.create_device(
               m_gpu, usize{kShadowSize} * kShadowSize * 4,
               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, error);
}

bool Renderer::ensure_shadow_image(std::string* error) {
    return m_shadow.image != VK_NULL_HANDLE ||
           create_image(&m_shadow, kDepthFormat, {kShadowSize, kShadowSize},
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT, error);
}

bool Renderer::ensure_glow(VkExtent2D size, std::string* error) {
    if (m_glow.image != VK_NULL_HANDLE && m_glow.extent.width >= size.width &&
        m_glow.extent.height >= size.height && m_glow_buffer[1].buffer != VK_NULL_HANDLE) {
        return true;
    }
    const VkExtent2D grown{std::max(size.width, m_glow.extent.width),
                           std::max(size.height, m_glow.extent.height)};
    vkDeviceWaitIdle(m_gpu.device());
    destroy_image(&m_glow);
    destroy_image(&m_glow_depth);
    m_glow_buffer[0].destroy(m_gpu);
    m_glow_buffer[1].destroy(m_gpu);
    const usize bytes = usize{grown.width} * grown.height * 16;
    constexpr VkBufferUsageFlags kUsage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    return create_image(&m_glow, kGlowFormat, grown,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, error) &&
           create_image(&m_glow_depth, kDepthFormat, grown, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT, error) &&
           m_glow_buffer[0].create_device(m_gpu, bytes, kUsage, error) &&
           m_glow_buffer[1].create_device(m_gpu, bytes, kUsage, error);
}

// Where the model is drawn from: the camera, or the light for the shadow map.
struct Renderer::ModelPass {
    VkDeviceAddress frame = 0, palette = 0, instances = 0;
    Vec3 eye, forward;
    bool ortho = false;
};

// Draws the bricks of one part (0: all of them) with the transform of instance `index`: one draw per
// brick and visible face group (groups facing away are skipped).
void Renderer::draw_part(VkCommandBuffer cmd, const ModelPass& pass, const ModelMeshes& meshes, u32 part,
                         usize index, const model::Affine& m) {
    const model::Affine to_part = inverse(m); // face groups are culled in the part's own space
    const model::Vec3 e = to_part.point({pass.eye.x, pass.eye.y, pass.eye.z});
    const model::Vec3 fw = to_part.vector({pass.forward.x, pass.forward.y, pass.forward.z});
    ModelPush push{};
    push.instance = pass.instances + index * sizeof(InstanceData);
    push.frame = pass.frame;
    push.arena = meshes.arena_address();
    push.palette = pass.palette;
    for (const BrickDraw& d : meshes.draws()) {
        if (part != 0 && d.part != part) {
            continue;
        }
        push.origin_base[0] = d.origin.x;
        push.origin_base[1] = d.origin.y;
        push.origin_base[2] = d.origin.z;
        push.origin_base[3] = static_cast<i32>(d.base);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), &push);
        const f32 lo[3] = {static_cast<f32>(d.origin.x), static_cast<f32>(d.origin.y),
                           static_cast<f32>(d.origin.z)};
        for (u32 face = 0; face < 6; ++face) {
            const u32 n = d.face_count[face];
            if (n == 0) {
                continue;
            }
            const u32 axis = face >> 1;
            const bool positive = (face & 1u) == 0;
            // A +X face is seen only from x > its plane, and the planes lie in [lo, lo + 32].
            const bool visible = pass.ortho ? (positive ? fw[axis] < 1e-4f : fw[axis] > -1e-4f)
                                            : (positive ? e[axis] > lo[axis] : e[axis] < lo[axis] + 32.0f);
            if (!visible) {
                continue;
            }
            vkCmdDraw(cmd, n * 6, 1, d.face_start[face] * 6, 0);
            ++m_stats.draws;
            m_stats.quads_drawn += n;
        }
    }
}

void Renderer::draw_model(VkCommandBuffer cmd, const ModelPass& pass, const Scene& scene, VkPipeline pipeline,
                          bool ghosts) {
    if (!scene.model || pass.instances == 0) {
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    for (usize i = 0; i < scene.instances.size(); ++i) {
        if (scene.instances[i].ghost == ghosts) {
            draw_part(cmd, pass, m_meshes, scene.instances[i].part, i + 1, scene.instances[i].transform);
        }
    }
}

namespace {

void begin_pass(VkCommandBuffer cmd, VkImageView color, VkImageView depth, bool keep_depth, VkExtent2D size) {
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = color;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    da.imageView = depth;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // to 0: far (reversed Z)
    da.storeOp = keep_depth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, size};
    ri.layerCount = 1;
    ri.colorAttachmentCount = color != VK_NULL_HANDLE ? 1 : 0;
    ri.pColorAttachments = &ca;
    ri.pDepthAttachment = &da;
    vkCmdBeginRendering(cmd, &ri);
    const VkViewport vp{0, 0, static_cast<f32>(size.width), static_cast<f32>(size.height), 0, 1};
    const VkRect2D sc{{0, 0}, size};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

void depth_target_barrier(VkCommandBuffer cmd, VkImage image) {
    constexpr VkPipelineStageFlags2 kTests =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    image_barrier(cmd, image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, kTests | VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, kTests,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
}

// Buffer writes become visible to the shader stages (and the other way round for reuse).
void memory_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src, VkAccessFlags2 src_access,
                    VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = src;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst;
    b.dstAccessMask = dst_access;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void copy_to_buffer(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout layout,
                    VkPipelineStageFlags2 stage, VkAccessFlags2 access, VkBuffer buffer, VkExtent2D size,
                    VkPipelineStageFlags2 readers, usize offset = 0) {
    image_barrier(cmd, image, aspect, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stage, access,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    // The frame before may still read the buffer.
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                   VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = offset;
    copy.imageSubresource = {aspect, 0, 0, 1};
    copy.imageExtent = {size.width, size.height, 1};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    memory_barrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, readers,
                   VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

} // namespace

void Renderer::record_shadow(VkCommandBuffer cmd, const ModelPass& pass, const Scene& scene) {
    depth_target_barrier(cmd, m_shadow.image);
    begin_pass(cmd, VK_NULL_HANDLE, m_shadow.view, true, m_shadow.extent);
    draw_model(cmd, pass, scene, m_shadow_pipeline);
    vkCmdEndRendering(cmd);
    copy_to_buffer(cmd, m_shadow.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, m_shadow_buffer.buffer, m_shadow.extent,
                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
}

void Renderer::place_cascades(const Scene& scene, Vec3 eye, IVec3 anchor, Vec3 to_light, u32 slot,
                              bool offscreen) {
    const WorldScene& w = scene.world;
    m_cascade_count = 0;
    const u32 count = std::min(w.shadows, WorldMeshes::kShadowMaps);
    // The moon is too weak for them. A cut and a plan show rooms and need none.
    if (!w.world || !w.clock || count == 0 || w.to_sun.y <= 0 || w.cut || w.scale != 1.0f ||
        scene.camera.ortho) {
        for (Cascade& c : m_cascades) {
            c.valid = false;
        }
        return;
    }
    if (m_cascade_room < count) {
        vkDeviceWaitIdle(m_gpu.device());
        m_cascade_buffer.destroy(m_gpu);
        m_cascade_room = 0;
        std::string error;
        if (!ensure_shadow_image(&error) ||
            !m_cascade_buffer.create_device(
                m_gpu, usize{kShadowSize} * kShadowSize * 4 * count,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &error)) {
            if (!m_cascade_failed) {
                VF_WARN("render", "shadows of the sun: {}", error);
            }
            m_cascade_failed = true;
            return;
        }
        m_cascade_room = count;
        for (Cascade& c : m_cascades) {
            c.valid = false;
        }
    }
    if (w.epoch != m_cascade_epoch) {
        m_cascade_epoch = w.epoch;
        for (Cascade& c : m_cascades) {
            c.valid = false;
        }
    }
    // The sun goes in small steps, or all edges would crawl all the time: 0.1 degrees are 2 cm for a tree.
    if (offscreen || length(to_light - m_cascade_sun) > 0.0017f) {
        m_cascade_sun = to_light;
    }
    const Vec3 sun = m_cascade_sun, forward = sun * -1.0f;
    const Vec3 up = std::abs(sun.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
    const Vec3 side = normalize(cross(forward, up)), over = cross(side, forward);
    m_cascade_count = count;
    for (u32 i = 0; i < count; ++i) {
        Cascade& c = m_cascades[i];
        const f32 reach = kCascadeReach[i];
        const IVec3 moved = anchor - c.anchor;
        const Vec3 shift{static_cast<f32>(moved.x), static_cast<f32>(moved.y), static_cast<f32>(moved.z)};
        // Far ones in turns: the second in every other frame, the third in every fourth.
        const bool turn = i == 0 || (m_frame_count + i) % (i == 1 ? 2 : 4) == 0;
        c.draw = offscreen || !c.valid || turn || length(eye + shift - c.eye) > reach * 0.03f;
        if (!c.draw) { // as it was, seen from the new anchor
            for (int r = 0; r < 3; ++r) {
                c.to_map.at(r, 3) +=
                    c.to_map.at(r, 0) * shift.x + c.to_map.at(r, 1) * shift.y + c.to_map.at(r, 2) * shift.z;
            }
            c.eye = c.eye - shift;
            c.anchor = anchor;
            continue;
        }
        // In whole samples of the map, counted from the origin of the world: edges stand still when the eye
        // moves.
        const f64 grain = 2.0 * static_cast<f64>(reach) / kShadowSize;
        const auto snap = [&](Vec3 axis) {
            const f64 at = static_cast<f64>(axis.x) * (anchor.x + static_cast<f64>(eye.x)) +
                           static_cast<f64>(axis.y) * (anchor.y + static_cast<f64>(eye.y)) +
                           static_cast<f64>(axis.z) * (anchor.z + static_cast<f64>(eye.z));
            return static_cast<f32>(std::floor(at / grain) * grain - at);
        };
        const Vec3 middle = eye + side * snap(side) + over * snap(over);
        constexpr f32 kBefore = 160; // metres towards the sun from where something may give a shadow
        c.to_map = ortho_reverse_z(reach, 1.0f, 0.0f, reach * 2 + kBefore) *
                   look_at(middle + sun * (reach + kBefore), middle, up);
        c.anchor = anchor;
        c.eye = eye;
        c.valid = !offscreen; // a picture has a camera of its own
        c.casters = m_world.casters(m_gpu, slot, i, c.to_map, forward, anchor, i == 0);
    }
}

void Renderer::record_cascades(VkCommandBuffer cmd, const Frame& f, u32 slot) {
    for (u32 i = 0; i < m_cascade_count; ++i) {
        const Cascade& c = m_cascades[i];
        if (!c.draw) {
            continue;
        }
        const u64 frame = f.world_data.address + kWorldFrameStep * (1 + i);
        depth_target_barrier(cmd, m_shadow.image);
        begin_pass(cmd, VK_NULL_HANDLE, m_shadow.view, true, m_shadow.extent);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(frame), &frame);
        vkCmdBindIndexBuffer(cmd, m_quad_indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        const auto run = [&](VkPipeline pipeline, u32 first, u32 end) {
            if (first < end) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            }
            while (first < end) {
                const u32 n = std::min(end - first, m_limits.maxDrawIndirectCount);
                vkCmdDrawIndexedIndirect(cmd, m_world.caster_commands(slot, i),
                                         u64{first} * sizeof(VkDrawIndexedIndirectCommand), n,
                                         sizeof(VkDrawIndexedIndirectCommand));
                ++m_stats.draws;
                first += n;
            }
        };
        run(m_cast_pipeline, 0, c.casters.solid);
        run(m_cast_holes_pipeline, c.casters.solid, c.casters.all);
        m_entities.draw_casters(cmd, m_layout, kStages, m_cast_entity_pipeline, frame, slot);
        vkCmdEndRendering(cmd);
        copy_to_buffer(cmd, m_shadow.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                       VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                       VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, m_cascade_buffer.buffer,
                       m_shadow.extent, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       usize{kShadowSize} * kShadowSize * 4 * i);
    }
}

void Renderer::record_glow(VkCommandBuffer cmd, const ModelPass& pass, const Scene& scene, VkExtent2D size) {
    depth_target_barrier(cmd, m_glow_depth.image);
    image_barrier(cmd, m_glow.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    begin_pass(cmd, m_glow.view, m_glow_depth.view, false, size);
    draw_model(cmd, pass, scene, m_glow_pipeline);
    vkCmdEndRendering(cmd);
    copy_to_buffer(cmd, m_glow.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   m_glow_buffer[0].buffer, size, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_blur_pipeline);
    for (u32 axis = 0; axis < 2; ++axis) {
        BlurPush push{};
        push.source = m_glow_buffer[axis].address;
        push.target = m_glow_buffer[1 - axis].address;
        push.size[0] = size.width, push.size[1] = size.height;
        push.axis[axis] = 1;
        push.sigma = std::max(0.7f, static_cast<f32>(size.height) * 0.016f);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
        memory_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                       VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }
}

void Renderer::record_scene(Frame& f, Scene& scene, VkImage color, VkImageView color_view, const Image& depth,
                            VkExtent2D extent, bool offscreen) {
    const u64 t0 = platform::now_ns();
    const VkDevice dev = m_gpu.device();
    const u64 frame = ++m_frame_count;
    f.frame_index = frame;
    // Frames up to frame - kFramesInFlight are done (their slot fence was waited for); this frame
    // no longer reads ranges freed now, the previous one still may.
    const u64 completed = frame > kFramesInFlight ? frame - kFramesInFlight : 0;
    m_meshes.update(m_gpu, scene.model, scene.doc, *m_pool, frame - 1, completed);
    {
        const MeshSource sel{1, scene.selection, scene.selection_offset, true, 0};
        const bool has = scene.model && scene.selection && scene.selection_key != 0;
        m_selection_meshes.update_sources(
            m_gpu, has ? std::span<const MeshSource>(&sel, 1) : std::span<const MeshSource>{},
            has ? scene.selection_key : 0, *m_pool, frame - 1, completed);
    }

    // Per-frame data and palette of this slot.
    // The 3D view's rectangle (the whole target unless the editor docks panels around it).
    VkRect2D view_rect{{0, 0}, extent};
    if (scene.rect_w > 0 && scene.rect_h > 0) {
        const i32 x = std::clamp(scene.rect_x, 0, static_cast<i32>(extent.width) - 1);
        const i32 y = std::clamp(scene.rect_y, 0, static_cast<i32>(extent.height) - 1);
        view_rect = {{x, y},
                     {std::min(scene.rect_w, extent.width - static_cast<u32>(x)),
                      std::min(scene.rect_h, extent.height - static_cast<u32>(y))}};
    }
    const f32 aspect =
        static_cast<f32>(view_rect.extent.width) / static_cast<f32>(std::max(1u, view_rect.extent.height));
    const Mat4 vp = scene.camera.view_projection(aspect);
    const Mat4 inv = inverse(vp);
    FrameData fd{};
    std::memcpy(fd.view_proj, vp.m, sizeof(fd.view_proj));
    std::memcpy(fd.inv_view_proj, inv.m, sizeof(fd.inv_view_proj));
    const Vec3 eye = scene.camera.eye();
    fd.eye[0] = eye.x, fd.eye[1] = eye.y, fd.eye[2] = eye.z, fd.eye[3] = scene.camera.ortho ? 1.0f : 0.0f;
    // Key light from the upper right behind the camera, so faces turned to the viewer are lit.
    const Vec3 f_dir = scene.camera.forward();
    const Vec3 right = normalize(cross(f_dir, Vec3{0, 1, 0}));
    Vec3 light = normalize(right * 0.45f + Vec3{0, 0.8f, 0} - f_dir * 0.6f);
    const bool lit = scene.light.shading != Shading::Solid && !scene.xray;
    if (lit &&
        scene.light.shading == Shading::Studio) { // from the left and above, whatever the camera's pitch
        const Vec3 level = normalize(cross(right, Vec3{0, 1, 0})); // towards the viewer, horizontal
        light = normalize(right * -0.62f + Vec3{0, 0.95f, 0} + level * 0.62f);
    } else if (lit) {
        const f32 c = std::cos(scene.light.sun_pitch);
        light = {std::sin(scene.light.sun_yaw) * c, std::sin(scene.light.sun_pitch),
                 std::cos(scene.light.sun_yaw) * c};
    }
    std::string lit_error;
    const VkExtent2D glow_size{(view_rect.extent.width + kGlowScale - 1) / kGlowScale,
                               (view_rect.extent.height + kGlowScale - 1) / kGlowScale};
    const bool game = lit && scene.light.shading == Shading::Game;
    const bool glow = lit && !game && scene.light.glow && scene.model &&
                      std::any_of(scene.model->palette.begin(), scene.model->palette.end(),
                                  [](const model::PaletteEntry& e) {
                                      return e.material == model::Material::Emissive && e.emission > 0;
                                  }) &&
                      ensure_glow(glow_size, &lit_error);
    bool shadows = lit && !game && scene.light.shadows && light.y > 0.05f && lit_error.empty() &&
                   ensure_shadow(&lit_error);
    if (!lit_error.empty()) {
        VF_WARN("render", "shadows and glow: {}", lit_error);
    }
    fd.light_dir[0] = light.x, fd.light_dir[1] = light.y, fd.light_dir[2] = light.z;
    fd.clip_min[0] = scene.clip_min.x, fd.clip_min[1] = scene.clip_min.y, fd.clip_min[2] = scene.clip_min.z;
    fd.clip_min[3] = scene.clip ? 1 : 0;
    fd.clip_max[0] = scene.clip_max.x, fd.clip_max[1] = scene.clip_max.y, fd.clip_max[2] = scene.clip_max.z;
    fd.viewport[0] = static_cast<f32>(view_rect.extent.width);
    fd.viewport[1] = static_cast<f32>(view_rect.extent.height);
    fd.options[0] = scene.ao ? 1u : 0u;
    fd.options[1] = scene.grid ? 1u : 0u;
    fd.camera_forward[0] = f_dir.x, fd.camera_forward[1] = f_dir.y, fd.camera_forward[2] = f_dir.z;
    fd.lighting[0] = lit ? static_cast<f32>(scene.light.shading) : 0.0f;
    // The light sees every drawn brick: a sphere around their boxes.
    Vec3 light_eye{};
    if (shadows) {
        Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (const PartInstance& in : scene.instances) {
            for (const BrickDraw& d : m_meshes.draws()) {
                for (u32 c = 0; c < 8 && d.part == in.part && !in.ghost; ++c) {
                    const model::Vec3 p =
                        in.transform.point({static_cast<f32>(d.origin.x + ((c & 1) != 0 ? 32 : 0)),
                                            static_cast<f32>(d.origin.y + ((c & 2) != 0 ? 32 : 0)),
                                            static_cast<f32>(d.origin.z + ((c & 4) != 0 ? 32 : 0))});
                    lo = {std::min(lo.x, p[0]), std::min(lo.y, p[1]), std::min(lo.z, p[2])};
                    hi = {std::max(hi.x, p[0]), std::max(hi.y, p[1]), std::max(hi.z, p[2])};
                }
            }
        }
        shadows = lo.x < hi.x;
        const Vec3 mid = (lo + hi) * 0.5f;
        const f32 radius = std::max(1.0f, length(hi - lo) * 0.5f);
        light_eye = mid + light * (radius * 2.0f);
        const Vec3 up = std::abs(light.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        const Mat4 lvp = ortho_reverse_z(radius, 1.0f, 0.0f, radius * 4.0f) * look_at(light_eye, mid, up);
        std::memcpy(fd.light_view_proj, lvp.m, sizeof(fd.light_view_proj));
        fd.lighting[1] = radius * 2.0f / static_cast<f32>(kShadowSize);
        fd.shadow_map = m_shadow_buffer.address;
        fd.shadow[0] = shadows ? kShadowSize : 0;
    }
    std::memcpy(f.frame_data.mapped, &fd, sizeof(fd));
    std::memcpy(fd.view_proj, fd.light_view_proj, sizeof(fd.view_proj));
    std::memcpy(f.frame_data.mapped + kLightFrame, &fd, sizeof(fd));
    f.frame_data.flush(m_gpu, 0, kLightFrame + sizeof(fd));
    if (scene.model) {
        const u64 h = palette_hash(*scene.model);
        if (h != f.palette_hash) {
            u32* dst = reinterpret_cast<u32*>(f.palette.mapped);
            const usize n = std::min<usize>(scene.model->palette.size(), kPaletteEntries);
            for (usize i = 0; i < n; ++i) {
                const model::PaletteEntry& e = scene.model->palette[i];
                dst[i] = u32{e.r} | u32{e.g} << 8 | u32{e.b} << 16 | u32{e.a} << 24;
                dst[kPaletteEntries + i] = pack_material(e);
            }
            f.palette.flush(m_gpu, 0, n * 4);
            f.palette.flush(m_gpu, usize{kPaletteEntries} * 4, n * 4);
            f.palette_hash = h;
        }
    }

    // Instance 0 is the identity (the selection mask); pictures follow the instances.
    const bool pictures = upload_pictures(scene, frame, completed) && !scene.pictures.empty();
    bool instances = true;
    {
        const usize count = 1 + scene.instances.size() + (pictures ? scene.pictures.size() : 0);
        const usize bytes = count * sizeof(InstanceData);
        if (f.instances.size < bytes) { // this slot's previous frame is done: safe to replace
            f.instances.destroy(m_gpu);
            std::string error;
            instances = f.instances.create(m_gpu, bytes * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error);
            if (!instances) {
                VF_WARN("render", "part transforms: {}", error);
            }
        }
        if (instances) {
            InstanceData* dst = reinterpret_cast<InstanceData*>(f.instances.mapped);
            const model::Affine unit;
            std::memcpy(dst->rows, unit.m, sizeof(dst->rows));
            // The mask lies on faces of its part, whatever layer that has: it goes above all of them.
            dst->tint[3] = -static_cast<f32>(scene.instances.size());
            ++dst;
            u32 layer = 0;
            for (const PartInstance& in : scene.instances) {
                std::memcpy(dst->rows, in.transform.m, sizeof(dst->rows));
                std::memcpy(dst->tint, in.tint, sizeof(dst->tint));
                if (!in.ghost) { // the order of the parts, model.slang
                    dst->tint[3] = -static_cast<f32>(layer++);
                }
                ++dst;
            }
            for (usize i = 0; pictures && i < scene.pictures.size(); ++i, ++dst) {
                const Picture& p = scene.pictures[i];
                PictureData pd{};
                std::copy(p.corner.begin(), p.corner.end(), pd.corner);
                std::copy(p.right.begin(), p.right.end(), pd.right);
                std::copy(p.down.begin(), p.down.end(), pd.down);
                pd.size[0] = p.image->width;
                pd.size[1] = p.image->height;
                pd.opacity = p.opacity;
                std::memcpy(dst, &pd, sizeof(pd));
            }
            f.instances.flush(m_gpu, 0, bytes);
        }
    }

    u32 world_draws = 0;
    bool far = false;
    const bool sky = (scene.world.world || (game && scene.sky)) && !scene.transparent;
    if (scene.world.world || sky) {
        // Everything relative to a chunk corner near the eye: floats stay exact far from the origin.
        const auto chunk = [](f32 v) { return static_cast<i32>(std::floor(v / 32.0f)); };
        const f32 scale = scene.world.scale;
        const Vec3 at = (eye - scene.world.origin) * (1.0f / scale);
        const IVec3 eye_chunk{chunk(at.x), chunk(at.y), chunk(at.z)};
        const IVec3 anchor{eye_chunk.x * 32, eye_chunk.y * 32, eye_chunk.z * 32};
        const Vec3 base{static_cast<f32>(anchor.x), static_cast<f32>(anchor.y), static_cast<f32>(anchor.z)};
        OrbitCamera cam = scene.camera;
        cam.target = cam.target - base + cam.fine;
        Mat4 wvp = cam.view_projection(aspect);
        Vec3 weye = cam.eye();
        if (scale != 1.0f) { // the camera of the models as it is, so that depths agree
            Mat4 place;
            place.at(0, 0) = place.at(1, 1) = place.at(2, 2) = scale;
            const Vec3 corner = base * scale + scene.world.origin;
            place.at(0, 3) = corner.x, place.at(1, 3) = corner.y, place.at(2, 3) = corner.z;
            wvp = vp * place;
            weye = at - base;
        }
        const Mat4 winv = inverse(wvp);
        f32 fade[2] = {};
        if (scene.world.world) {
            m_world.update(m_gpu, scene.world, eye_chunk, offscreen, *m_pool, frame - 1, completed);
            m_occlusion.begin(m_gpu, static_cast<u32>(frame % kFramesInFlight), frame, weye, anchor,
                              !offscreen && !scene.world.cut && !scene.camera.ortho && scale == 1.0f);
            WorldScene land = scene.world;
            // Not in a cut, a plan or a world among models.
            const bool open = !scene.world.cut && !scene.camera.ortho && scale == 1.0f;
            const f32 reach = scene.world.fog_end[0];
            if (open && scene.world.far.land && scene.world.far_distance > reach && reach > 64.0f &&
                (offscreen || m_far.whole())) {
                land.fade_end = reach;
                land.fade = std::min(reach / 4, 96.0f);
                fade[0] = land.fade_end, fade[1] = land.fade;
            }
            world_draws = m_world.cull(m_gpu, static_cast<u32>(frame % kFramesInFlight), land, wvp, weye,
                                       scene.camera.ortho, f_dir, anchor, m_occlusion);
            far = m_far.prepare(m_gpu, static_cast<u32>(frame % kFramesInFlight), scene.world.far,
                                scene.world.epoch, open ? scene.world.far_distance : 0.0f, m_world, wvp, weye,
                                anchor, fade[1] > 0 ? fade[0] - fade[1] : 1e9f, offscreen, *m_pool, frame - 1,
                                completed, m_occlusion);
            m_occlusion.flush(m_gpu);
            m_particles.prepare(m_gpu, scene.particles, m_world, anchor,
                                static_cast<u32>(frame % kFramesInFlight));
            m_air.prepare(m_gpu, scene.air, weye, anchor, scene.world.seconds,
                          static_cast<u32>(frame % kFramesInFlight));
            m_entities.prepare(m_gpu, scene.entities, m_world, anchor,
                               static_cast<u32>(frame % kFramesInFlight), offscreen, *m_pool, frame - 1,
                               completed);
        }
        WorldFrame wf{};
        std::memcpy(wf.view_proj, wvp.m, sizeof(wf.view_proj));
        std::memcpy(wf.inv_view_proj, winv.m, sizeof(wf.inv_view_proj));
        wf.eye[0] = weye.x, wf.eye[1] = weye.y, wf.eye[2] = weye.z,
        wf.eye[3] = scene.camera.ortho ? 1.0f : 0.0f;
        wf.forward[0] = f_dir.x, wf.forward[1] = f_dir.y, wf.forward[2] = f_dir.z;
        wf.forward[3] = 900.0f + scene.camera.distance * 2.0f / scale; // what the camera looks at stays clear
        const f32 sc = std::cos(scene.light.sun_pitch);
        SkyLight air = scene.world.clock
                           ? sky_at(scene.world.to_sun)
                           : day_sky({std::sin(scene.light.sun_yaw) * sc, std::sin(scene.light.sun_pitch),
                                      std::cos(scene.light.sun_yaw) * sc});
        const AirScene& sky_now = scene.air;
        cover(&air, sky_now.clouds, sky_now.flash);
        const auto put = [](f32* to, Vec3 v, f32 w) { to[0] = v.x, to[1] = v.y, to[2] = v.z, to[3] = w; };
        put(wf.light, air.to_light, 0);
        put(wf.to_sun, air.to_sun, air.sun);
        put(wf.direct, air.direct, air.stars);
        put(wf.below, air.below, 0);
        put(wf.above, air.above, air.brightness);
        put(wf.ground, air.ground, 0);
        put(wf.horizon, air.horizon, 0);
        put(wf.zenith, air.zenith, 0);
        put(wf.dusk, air.dusk, 0);
        wf.fog[2] = fade[0], wf.fog[3] = fade[1];
        wf.fog[0] = scene.world.fog_end[0], wf.fog[1] = scene.world.fog_end[1];
        if (far) { // the land goes on: only its own end is hidden
            wf.forward[3] = std::max(wf.forward[3], scene.world.far_distance);
            wf.fog[0] = scene.world.far_distance, wf.fog[1] = 1e6f;
        }
        if (const f32 thick = 12 * sky_now.fog + 1.5f * sky_now.rain + 5 * sky_now.snow; thick > 0) {
            wf.forward[3] /= 1 + thick;
        }
        wf.weather[0] = sky_now.clouds, wf.weather[1] = sky_now.rain, wf.weather[2] = sky_now.snow;
        wf.weather[3] = sky_now.flash;
        wf.ground_look[0] = sky_now.wet, wf.ground_look[1] = sky_now.white;
        wf.wind[0] = sky_now.wind[0], wf.wind[2] = sky_now.wind[1];
        // The clouds stand still over the land while the eye goes below them.
        constexpr f64 kRepeat = 40960;
        wf.wind[1] = static_cast<f32>(
            std::fmod(sky_now.drift[0] - static_cast<f64>(weye.x) - static_cast<f64>(anchor.x), kRepeat));
        wf.wind[3] = static_cast<f32>(
            std::fmod(sky_now.drift[1] - static_cast<f64>(weye.z) - static_cast<f64>(anchor.z), kRepeat));
        wf.air = scene.world.world ? m_air.data(static_cast<u32>(frame % kFramesInFlight)) : 0;
        wf.anchor[0] = anchor.x, wf.anchor[1] = anchor.y, wf.anchor[2] = anchor.z;
        wf.anchor[3] = scene.world.cut ? scene.world.cut_y - anchor.y : 1 << 30;
        const IVec3 marked = scene.world.mark_at - anchor;
        wf.mark[0] = marked.x, wf.mark[1] = marked.y, wf.mark[2] = marked.z;
        wf.mark[3] = scene.world.mark ? 1 : 0;
        wf.cracks[0] = scene.world.cracks;
        wf.cracks[1] = scene.world.plants;
        wf.cracks[2] = static_cast<f32>(std::fmod(scene.world.seconds, 4096.0));
        if (scene.world.eye_in != 0 && !scene.camera.ortho) {
            const u32 c = m_world.color_of(scene.world.eye_in);
            const bool shines =
                scene.world.registry->type_of(static_cast<world::VoxelState>(scene.world.eye_in)).light[0] !=
                0;
            const f32 lit_by = shines ? 1.0f : air.brightness; // lava is as bright at night
            for (u32 i = 0; i < 3; ++i) {
                wf.fluid[i] = srgb_to_linear(static_cast<f32>(c >> (8 * i) & 255) / 255.0f) * 0.6f * lit_by;
            }
            const bool clear =
                (scene.world.registry->flags(static_cast<world::VoxelState>(scene.world.eye_in)) &
                 world::kVoxelOpaque) == 0;
            wf.fluid[3] = clear ? 0.07f : 1.5f;
        }
        wf.options[0] = scene.ao ? 1u : 0u;
        wf.options[1] = m_world.texture_size();
        wf.options[2] = WorldLooks::layer_texels(m_world.texture_size());
        wf.items = m_world.items(static_cast<u32>(frame % kFramesInFlight));
        wf.states = m_world.states();
        wf.texels = m_world.texels();
        wf.quads = m_world.quads();
        wf.options[3] = scene.world.cut ? 1u : 0u;
        place_cascades(scene, weye, anchor, air.to_light, static_cast<u32>(frame % kFramesInFlight),
                       offscreen);
        wf.shadow_size[0] = m_cascade_count, wf.shadow_size[1] = kShadowSize;
        wf.shadow_map = m_cascade_buffer.address;
        wf.shadow[3] = std::min(1.0f, air.direct.y * 2.0f);
        for (u32 i = 0; i < m_cascade_count; ++i) {
            wf.shadow[i] = kCascadeReach[i];
            std::memcpy(wf.shadow_proj[i], m_cascades[i].to_map.m, sizeof(wf.shadow_proj[i]));
        }
        std::memcpy(f.world_data.mapped, &wf, sizeof(wf));
        for (u32 i = 0; i < m_cascade_count; ++i) {
            std::memcpy(wf.view_proj, m_cascades[i].to_map.m, sizeof(wf.view_proj));
            wf.items = m_world.caster_items(static_cast<u32>(frame % kFramesInFlight), i);
            std::memcpy(f.world_data.mapped + kWorldFrameStep * (1 + i), &wf, sizeof(wf));
        }
        f.world_data.flush(m_gpu, 0, kWorldFrameStep * (1 + m_cascade_count));
    }

    vkResetFences(dev, 1, &f.done);
    vkResetCommandPool(dev, f.pool, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkCommandBuffer cmd = f.cmd;
    vkBeginCommandBuffer(cmd, &bi);
    const u32 slot = static_cast<u32>(frame % kFramesInFlight);
    if (m_timestamps != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(cmd, m_timestamps, slot * 2, 2);
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, m_timestamps, slot * 2);
    }
    if (scene.world.world) {
        m_occlusion.reset(cmd);
    }
    m_stats.draws = 0;
    m_stats.quads_drawn = 0;
    const ModelPass view_pass{
        f.frame_data.address, f.palette.address, instances ? f.instances.address : 0, eye, f_dir,
        scene.camera.ortho};
    if (shadows) {
        ModelPass p = view_pass;
        p.frame += kLightFrame;
        p.eye = light_eye;
        p.forward = light * -1.0f;
        p.ortho = true;
        record_shadow(cmd, p, scene);
    }
    m_stats.shadow_maps = scene.world.world ? m_cascade_count : 0;
    if (scene.world.world) {
        record_cascades(cmd, f, slot);
    }
    if (glow) {
        record_glow(cmd, view_pass, scene, glow_size);
    }
    image_barrier(cmd, color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    image_barrier(cmd, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = color_view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    // The background covers every pixel; without one the picture starts empty.
    ca.loadOp = scene.transparent ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    da.imageView = depth.view;
    da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    da.clearValue.depthStencil = {0.0f, 0}; // reversed Z: far
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, extent};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    ri.pDepthAttachment = &da;
    vkCmdBeginRendering(cmd, &ri);
    const VkViewport viewport{0, 0, static_cast<f32>(extent.width), static_cast<f32>(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    // Background gradient.
    const f32 bg[8] = {srgb_to_linear(scene.background_top[0]),    srgb_to_linear(scene.background_top[1]),
                       srgb_to_linear(scene.background_top[2]),    1.0f,
                       srgb_to_linear(scene.background_bottom[0]), srgb_to_linear(scene.background_bottom[1]),
                       srgb_to_linear(scene.background_bottom[2]), 1.0f};
    if (!scene.transparent) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_bg_pipeline);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(bg), bg);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }

    // The model and the grid fill the view rectangle.
    const VkViewport view_vp{static_cast<f32>(view_rect.offset.x),
                             static_cast<f32>(view_rect.offset.y),
                             static_cast<f32>(view_rect.extent.width),
                             static_cast<f32>(view_rect.extent.height),
                             0,
                             1};
    vkCmdSetViewport(cmd, 0, 1, &view_vp);
    vkCmdSetScissor(cmd, 0, 1, &view_rect);

    if (scene.world.world || sky) {
        const u64 address = f.world_data.address;
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(address), &address);
        if (sky) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_sky_pipeline);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            m_stats.draws = 1;
        }
        vkCmdBindIndexBuffer(cmd, m_quad_indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        const auto run = [&](VkPipeline pipeline, u32 first, u32 end) {
            if (first == end) {
                return;
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            while (first < end) { // the limit may be all of u32: adding it would overflow
                const u32 n = std::min(end - first, m_limits.maxDrawIndirectCount);
                vkCmdDrawIndexedIndirect(cmd, m_world.commands(slot),
                                         u64{first} * sizeof(VkDrawIndexedIndirectCommand), n,
                                         sizeof(VkDrawIndexedIndirectCommand));
                ++m_stats.draws;
                first += n;
            }
        };
        if (world_draws != 0) {
            const u32 solid = m_world.solid_draws();
            run(m_solid_pipeline, 0, solid);
            run(m_world_pipeline, solid, m_world.fluid_draws());
        }
        if (far) { // after the chunks, which hide much of it
            const u64 push[2] = {address, m_far.data(slot)};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_far_pipeline);
            vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), push);
            m_far.draw(cmd);
            m_stats.draws += m_far.stats().drawn;
        }
        if (scene.world.world &&
            m_occlusion.asked() != 0) { // the land alone hides: before anything that moves
            const u64 push[2] = {address, m_occlusion.boxes()};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_hull_pipeline);
            vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), push);
            m_occlusion.draw(cmd);
        }
        m_stats.occlusion_asked = scene.world.world ? m_occlusion.asked() : 0;
        m_stats.occlusion_hid = scene.world.world ? m_occlusion.hid() : 0;
        m_stats.quads_drawn = scene.world.world ? m_world.stats().quads_drawn : 0;
        m_stats.quads_drawn += far ? m_far.stats().quads_drawn : 0;
        if (scene.world.world) {
            m_entities.draw(cmd, m_layout, kStages, m_entity_pipelines, address, slot);
            m_stats.draws += m_entities.stats().draws;
            m_stats.quads_drawn += m_entities.stats().quads;
        }
        if (scene.world.world && m_particles.count() != 0) {
            const u64 push[2] = {address, m_particles.data(slot)};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_particle_pipeline);
            vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), push);
            vkCmdDraw(cmd, 6, m_particles.count(), 0, 0);
            ++m_stats.draws;
            m_stats.quads_drawn += m_particles.count();
        }
        if (world_draws != 0) { // what is under water lies there already
            vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(address), &address);
            vkCmdBindIndexBuffer(cmd, m_quad_indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            run(m_fluid_pipeline, m_world.fluid_draws(), world_draws);
        }
        if (scene.world.world && m_air.drops().all() != 0) { // last: they are seen through
            struct {
                u64 frame;
                AirDrops drops;
            } push{address, m_air.drops()};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_drop_pipeline);
            vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), &push);
            vkCmdDraw(cmd, 6, push.drops.all(), 0, 0);
            ++m_stats.draws;
            m_stats.quads_drawn += push.drops.all();
        }
    }
    auto draw_grid = [&] {
        if (!scene.grid) {
            return;
        }
        const u64 frame_address = f.frame_data.address;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_grid_pipeline);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(frame_address), &frame_address);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    };
    if (scene.xray) { // the see-through model writes no depth: the grid goes under it
        draw_grid();
    }
    draw_model(cmd, view_pass, scene, m_ghost_pipeline,
               true); // under the model: its own colours stay readable
    draw_model(cmd, view_pass, scene,
               scene.xray ? m_xray_pipeline
               : lit      ? m_studio_pipeline
                          : m_model_pipeline);
    if (shadows) {
        const u64 frame_address = f.frame_data.address;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_floor_pipeline);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(frame_address), &frame_address);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    if (scene.model && instances && !m_selection_meshes.draws().empty()) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_select_pipeline);
        draw_part(cmd, view_pass, m_selection_meshes, 0, 0, model::Affine{});
    }
    if (!scene.xray) {
        draw_grid();
    }
    if (lit && scene.model && !model::glass_mask(*scene.model).empty()) {
        draw_model(cmd, view_pass, scene, m_glass_pipeline);
    }
    if (glow) {
        GlowPush push{};
        push.source = m_glow_buffer[0].address;
        push.size[0] = glow_size.width, push.size[1] = glow_size.height;
        push.origin[0] = view_vp.x, push.origin[1] = view_vp.y;
        push.extent[0] = view_vp.width, push.extent[1] = view_vp.height;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_glow_add_pipeline);
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), &push);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    if (pictures && instances) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_reference_pipeline);
        for (usize i = 0; i < scene.pictures.size(); ++i) {
            for (const Pixels& x : m_pixels) {
                if (x.key == scene.pictures[i].key) {
                    const PicturePush push{f.frame_data.address, x.buffer.address,
                                           f.instances.address +
                                               (1 + scene.instances.size() + i) * sizeof(InstanceData)};
                    vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(push), &push);
                    vkCmdDraw(cmd, 6, 1, 0, 0);
                }
            }
        }
    }
    vkCmdEndRendering(cmd);
    if (m_timestamps != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, m_timestamps, slot * 2 + 1);
        f.timed = true;
    }
    m_stats.frames = m_frame_count;
    m_stats.mesh = m_meshes.stats();
    m_stats.world = scene.world.world ? m_world.stats() : WorldStats{};
    m_stats.far = far ? m_far.stats() : FarStats{};
    m_stats.entities = scene.world.world ? m_entities.stats() : EntityStats{};
    m_stats.cpu_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
}

void Renderer::record_overlay(Frame& f, const Overlay& overlay, VkImage color, VkImageView view,
                              VkExtent2D extent) {
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, extent};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    image_barrier(f.cmd, color, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    vkCmdBeginRendering(f.cmd, &ri);
    overlay.record(f.cmd, overlay.user);
    vkCmdEndRendering(f.cmd);
}

// The small picture over the whole of the window's image, which is ready for overlays then.
static void record_stretch(VkCommandBuffer cmd, VkImage from, VkExtent2D from_size, VkImage to,
                           VkExtent2D to_size) {
    image_barrier(cmd, from, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);
    // The stage the semaphore of the image waits at comes first.
    image_barrier(cmd, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                  VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {static_cast<i32>(from_size.width), static_cast<i32>(from_size.height), 1};
    blit.dstOffsets[1] = {static_cast<i32>(to_size.width), static_cast<i32>(to_size.height), 1};
    vkCmdBlitImage(cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blit, VK_FILTER_LINEAR);
    image_barrier(cmd, to, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

bool Renderer::frame(Scene& scene, const Overlay* overlay, std::vector<u8>* capture_rgba) {
    if (!m_gpu.ready() || !m_window || m_lost) {
        return false;
    }
    std::string error;
    if (m_swapchain_dirty || m_swapchain == VK_NULL_HANDLE) {
        int w = 0, h = 0;
        platform::window_pixel_size(m_window, &w, &h);
        if (w <= 0 || h <= 0) {
            return false; // minimised
        }
        vkDeviceWaitIdle(m_gpu.device());
        if (!create_swapchain(&error)) {
            VF_ERROR("render", "{}", error);
            return false;
        }
    }
    if (capture_rgba) {
        std::string err;
        if (!ensure_readback(usize{m_extent.width} * m_extent.height * 4, &err)) {
            VF_ERROR("render", "window capture: {}", err);
            capture_rgba = nullptr;
        }
    }
    // Panels of the editor keep the whole picture: their view is a part of it.
    const VkExtent2D low{std::max(1u, static_cast<u32>(static_cast<f32>(m_extent.width) * m_scale + 0.5f)),
                         std::max(1u, static_cast<u32>(static_cast<f32>(m_extent.height) * m_scale + 0.5f))};
    bool small = m_scale < 1.0f && scene.world.world && scene.rect_w == 0;
    if (small && !ensure_target(&m_low_color, &m_low_depth, low, &error)) {
        VF_WARN("render", "scaled picture: {}", error);
        small = false;
    }
    Frame& f = begin_slot();
    const VkDevice dev = m_gpu.device();
    u32 image = 0;
    VkResult r = vkAcquireNextImageKHR(dev, m_swapchain, UINT64_MAX, f.acquired, VK_NULL_HANDLE, &image);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        m_swapchain_dirty = true;
        return false;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        VF_ERROR("render", "vkAcquireNextImageKHR: {}", vk_result_name(r));
        return false;
    }
    if (small) {
        record_scene(f, scene, m_low_color.image, m_low_color.view, m_low_depth, low, false);
        record_stretch(f.cmd, m_low_color.image, low, m_images[image], m_extent);
    } else {
        record_scene(f, scene, m_images[image], m_views[image], m_depth, m_extent, false);
    }
    if (overlay && overlay->record) {
        record_overlay(f, *overlay, m_images[image], m_views[image], m_extent);
    }
    if (capture_rgba) {
        image_barrier(f.cmd, m_images[image], VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {m_extent.width, m_extent.height, 1};
        vkCmdCopyImageToBuffer(f.cmd, m_images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               m_readback.buffer, 1, &copy);
        image_barrier(f.cmd, m_images[image], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                      VK_PIPELINE_STAGE_2_NONE, 0);
    } else {
        image_barrier(f.cmd, m_images[image], VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_NONE, 0);
    }
    vkEndCommandBuffer(f.cmd);

    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = f.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = m_render_done[image];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
    VkCommandBufferSubmitInfo cmd_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd_info.commandBuffer = f.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    if ((r = vkQueueSubmit2(m_gpu.queue(), 1, &submit, f.done)) != VK_SUCCESS) {
        VF_ERROR("render", "vkQueueSubmit2: {}", vk_result_name(r));
        m_lost = r == VK_ERROR_DEVICE_LOST;
        if (const std::string why = m_lost ? m_gpu.fault() : ""; !why.empty()) {
            VF_ERROR("render", "the driver about the lost card: {}", why);
        }
        return false;
    }
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &m_render_done[image];
    present.swapchainCount = 1;
    present.pSwapchains = &m_swapchain;
    present.pImageIndices = &image;
    r = vkQueuePresentKHR(m_gpu.queue(), &present);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
        m_swapchain_dirty = true;
    } else if (r != VK_SUCCESS) {
        VF_ERROR("render", "vkQueuePresentKHR: {}", vk_result_name(r));
    }
    if (capture_rgba) {
        if ((r = vkWaitForFences(dev, 1, &f.done, VK_TRUE, UINT64_MAX)) != VK_SUCCESS) {
            VF_ERROR("render", "window capture: {}", vk_result_name(r));
        } else {
            read_rgba(usize{m_extent.width} * m_extent.height * 4, capture_rgba);
        }
    }
    const u64 now = platform::now_ns();
    if (m_last_present_ns != 0) {
        m_intervals[m_interval_count % kIntervals] =
            static_cast<f32>(static_cast<f64>(now - m_last_present_ns) / 1e6);
        ++m_interval_count;
    }
    m_last_present_ns = now;
    return true;
}

// A colour image that is copied from, and its depth.
bool Renderer::ensure_target(Image* color, Image* depth, VkExtent2D extent, std::string* error) {
    if (color->image != VK_NULL_HANDLE && depth->image != VK_NULL_HANDLE &&
        color->extent.width == extent.width && color->extent.height == extent.height) {
        return true;
    }
    vkDeviceWaitIdle(m_gpu.device());
    destroy_image(color);
    destroy_image(depth);
    return create_image(color, m_color_format, extent,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, error) &&
           create_image(depth, kDepthFormat, extent, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT, error);
}

bool Renderer::ensure_readback(usize bytes, std::string* error) {
    if (m_readback.size >= bytes) {
        return true;
    }
    vkDeviceWaitIdle(m_gpu.device());
    m_readback.destroy(m_gpu);
    return m_readback.create(m_gpu, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, error, true);
}

void Renderer::read_rgba(usize bytes, std::vector<u8>* rgba, bool alpha) {
    m_readback.invalidate(m_gpu);
    rgba->resize(bytes);
    const u8* src = m_readback.mapped;
    const bool bgra = m_color_format == VK_FORMAT_B8G8R8A8_SRGB || m_color_format == VK_FORMAT_B8G8R8A8_UNORM;
    for (usize i = 0; i < bytes; i += 4) {
        (*rgba)[i + 0] = src[i + (bgra ? 2 : 0)];
        (*rgba)[i + 1] = src[i + 1];
        (*rgba)[i + 2] = src[i + (bgra ? 0 : 2)];
        (*rgba)[i + 3] = alpha ? src[i + 3] : u8{255};
        if (alpha && src[i + 3] != 0 && src[i + 3] != 255) { // colours come multiplied by the coverage
            for (usize c = 0; c < 3; ++c) {
                const f32 v = srgb_to_linear(static_cast<f32>((*rgba)[i + c]) / 255.0f) * 255.0f /
                              static_cast<f32>(src[i + 3]);
                (*rgba)[i + c] = static_cast<u8>(linear_to_srgb(std::min(v, 1.0f)) * 255.0f + 0.5f);
            }
        }
    }
}

bool Renderer::render_offscreen(Scene& scene, u32 width, u32 height, std::vector<u8>* rgba,
                                std::string* error, const Overlay* overlay) {
    if (!m_gpu.ready() || m_lost) {
        *error = m_lost ? "the graphics card was lost" : "the GPU is not ready";
        return false;
    }
    if (width == 0 || height == 0 || width > kMaxOffscreenSize || height > kMaxOffscreenSize) {
        *error = std::format("image size must be 1..{} pixels per side", kMaxOffscreenSize);
        return false;
    }
    const VkExtent2D extent{width, height};
    if (!ensure_target(&m_off_color, &m_off_depth, extent, error)) {
        return false;
    }
    const usize bytes = usize{width} * height * 4;
    if (!ensure_readback(bytes, error)) {
        return false;
    }
    Frame& f = begin_slot();
    record_scene(f, scene, m_off_color.image, m_off_color.view, m_off_depth, extent, true);
    if (overlay && overlay->record) {
        record_overlay(f, *overlay, m_off_color.image, m_off_color.view, extent);
    }
    image_barrier(f.cmd, m_off_color.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width, height, 1};
    vkCmdCopyImageToBuffer(f.cmd, m_off_color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_readback.buffer,
                           1, &copy);
    vkEndCommandBuffer(f.cmd);
    VkCommandBufferSubmitInfo cmd_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd_info.commandBuffer = f.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    VkResult r = vkQueueSubmit2(m_gpu.queue(), 1, &submit, f.done);
    if (r == VK_SUCCESS) {
        r = vkWaitForFences(m_gpu.device(), 1, &f.done, VK_TRUE, UINT64_MAX);
    }
    if (r != VK_SUCCESS) {
        *error = std::format("offscreen render failed: {}", vk_result_name(r));
        return false;
    }
    read_rgba(bytes, rgba, scene.transparent);
    return true;
}

void Renderer::shutdown() {
    if (!m_gpu.ready()) { // device creation failed: only the surface and the instance exist
        if (m_surface != VK_NULL_HANDLE && m_gpu.instance() != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(m_gpu.instance(), m_surface, nullptr);
        }
        m_surface = VK_NULL_HANDLE;
        m_gpu.destroy();
        return;
    }
    const VkDevice dev = m_gpu.device();
    vkDeviceWaitIdle(dev);
    m_meshes.shutdown(m_gpu);
    m_selection_meshes.shutdown(m_gpu);
    m_world.shutdown(m_gpu);
    m_far.shutdown(m_gpu);
    m_quad_indices.destroy(m_gpu);
    m_occlusion.shutdown(m_gpu);
    m_entities.shutdown(m_gpu);
    m_particles.shutdown(m_gpu);
    m_air.shutdown(m_gpu);
    for (Pixels& x : m_pixels) {
        x.buffer.destroy(m_gpu);
    }
    m_pixels.clear();
    destroy_pipelines();
    if (m_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(dev, m_layout, nullptr);
        m_layout = VK_NULL_HANDLE;
    }
    if (m_timestamps != VK_NULL_HANDLE) {
        vkDestroyQueryPool(dev, m_timestamps, nullptr);
        m_timestamps = VK_NULL_HANDLE;
    }
    for (Frame& f : m_frames) {
        if (f.pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(dev, f.pool, nullptr);
        }
        if (f.done != VK_NULL_HANDLE) {
            vkDestroyFence(dev, f.done, nullptr);
        }
        if (f.acquired != VK_NULL_HANDLE) {
            vkDestroySemaphore(dev, f.acquired, nullptr);
        }
        f.frame_data.destroy(m_gpu);
        f.palette.destroy(m_gpu);
        f.world_data.destroy(m_gpu);
        f.instances.destroy(m_gpu);
        f = Frame{};
    }
    for (Image* img :
         {&m_off_color, &m_off_depth, &m_low_color, &m_low_depth, &m_shadow, &m_glow, &m_glow_depth}) {
        destroy_image(img);
    }
    for (HostBuffer* b :
         {&m_readback, &m_shadow_buffer, &m_cascade_buffer, &m_glow_buffer[0], &m_glow_buffer[1]}) {
        b->destroy(m_gpu);
    }
    destroy_swapchain();
    if (m_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_gpu.instance(), m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
    m_gpu.destroy();
}

} // namespace vf::render
