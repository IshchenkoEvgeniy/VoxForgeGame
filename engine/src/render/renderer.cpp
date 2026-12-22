#include "render/renderer.h"

#include "core/log.h"
#include "model/model.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "shaders/background.spv.h"
#include "shaders/grid.spv.h"
#include "shaders/model.spv.h"
#include "shaders/reference.spv.h"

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
};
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
constexpr u32 kPushBytes = 48;

f32 srgb_to_linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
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
};

u64 palette_hash(const model::Model& m) {
    u64 h = 0xcbf29ce484222325ull ^ m.palette.size();
    for (const model::PaletteEntry& e : m.palette) {
        h = (h ^ (u64{e.r} | u64{e.g} << 8 | u64{e.b} << 16 | u64{e.a} << 24)) * 0x100000001b3ull;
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
    if (!m_gpu.create_device(m_surface, error)) {
        return false;
    }
    // The swapchain decides the colour format; pipelines are built for it.
    return create_swapchain(error) && init_common(error);
}

bool Renderer::init_offscreen(jobs::Pool* pool, bool validation, std::string* error) {
    m_pool = pool;
    return m_gpu.create_instance({}, validation, error) && m_gpu.create_device(VK_NULL_HANDLE, error) &&
           init_common(error);
}

bool Renderer::init_common(std::string* error) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(m_gpu.physical(), &props);
    if (props.limits.timestampComputeAndGraphics && props.limits.timestampPeriod > 0) {
        m_timestamp_period = props.limits.timestampPeriod;
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = kFramesInFlight * 2;
        if (vkCreateQueryPool(m_gpu.device(), &qi, nullptr, &m_timestamps) != VK_SUCCESS) {
            m_timestamp_period = 0;
        }
    }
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
        .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR) // vsync: the editor needs no more
        .set_desired_extent(static_cast<u32>(w), static_cast<u32>(h))
        .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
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
        if (!f.frame_data.create(m_gpu, sizeof(FrameData), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error) ||
            !f.palette.create(m_gpu, kPaletteEntries * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error)) {
            return false;
        }
    }
    return true;
}

bool Renderer::create_pipelines(std::string* error) {
    const VkDevice dev = m_gpu.device();
    if (m_layout == VK_NULL_HANDLE) {
        VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes};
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
                     "vs_main",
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
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1;
        cb.pAttachments = &att;
        const VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dyn.dynamicStateCount = 2;
        dyn.pDynamicStates = dyn_states;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &m_color_format;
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
    return true;
}

void Renderer::destroy_pipelines() {
    for (VkPipeline* p : {&m_bg_pipeline, &m_model_pipeline, &m_grid_pipeline, &m_select_pipeline,
                          &m_xray_pipeline, &m_ghost_pipeline, &m_reference_pipeline}) {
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

void Renderer::record_scene(Frame& f, Scene& scene, VkImage color, VkImageView color_view, const Image& depth,
                            VkExtent2D extent) {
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
    const Vec3 light = normalize(right * 0.45f + Vec3{0, 0.8f, 0} - f_dir * 0.6f);
    fd.light_dir[0] = light.x, fd.light_dir[1] = light.y, fd.light_dir[2] = light.z;
    fd.clip_min[0] = scene.clip_min.x, fd.clip_min[1] = scene.clip_min.y, fd.clip_min[2] = scene.clip_min.z;
    fd.clip_min[3] = scene.clip ? 1 : 0;
    fd.clip_max[0] = scene.clip_max.x, fd.clip_max[1] = scene.clip_max.y, fd.clip_max[2] = scene.clip_max.z;
    fd.viewport[0] = static_cast<f32>(view_rect.extent.width);
    fd.viewport[1] = static_cast<f32>(view_rect.extent.height);
    fd.options[0] = scene.ao ? 1u : 0u;
    fd.options[1] = scene.grid ? 1u : 0u;
    std::memcpy(f.frame_data.mapped, &fd, sizeof(fd));
    f.frame_data.flush(m_gpu, 0, sizeof(fd));
    if (scene.model) {
        const u64 h = palette_hash(*scene.model);
        if (h != f.palette_hash) {
            u32* dst = reinterpret_cast<u32*>(f.palette.mapped);
            const usize n = std::min<usize>(scene.model->palette.size(), kPaletteEntries);
            for (usize i = 0; i < n; ++i) {
                const model::PaletteEntry& e = scene.model->palette[i];
                dst[i] = u32{e.r} | u32{e.g} << 8 | u32{e.b} << 16 | u32{e.a} << 24;
            }
            f.palette.flush(m_gpu, 0, n * 4);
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
            ++dst;
            for (const PartInstance& in : scene.instances) {
                std::memcpy(dst->rows, in.transform.m, sizeof(dst->rows));
                std::memcpy(dst->tint, in.tint, sizeof(dst->tint));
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
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; // the background covers every pixel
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
    constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // Background gradient.
    const f32 bg[8] = {srgb_to_linear(scene.background_top[0]),    srgb_to_linear(scene.background_top[1]),
                       srgb_to_linear(scene.background_top[2]),    1.0f,
                       srgb_to_linear(scene.background_bottom[0]), srgb_to_linear(scene.background_bottom[1]),
                       srgb_to_linear(scene.background_bottom[2]), 1.0f};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_bg_pipeline);
    vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(bg), bg);
    vkCmdDraw(cmd, 3, 1, 0, 0);

    // The model and the grid fill the view rectangle.
    const VkViewport view_vp{static_cast<f32>(view_rect.offset.x),
                             static_cast<f32>(view_rect.offset.y),
                             static_cast<f32>(view_rect.extent.width),
                             static_cast<f32>(view_rect.extent.height),
                             0,
                             1};
    vkCmdSetViewport(cmd, 0, 1, &view_vp);
    vkCmdSetScissor(cmd, 0, 1, &view_rect);

    // Model: one draw per brick and visible face group (groups facing away are skipped). Then the
    // selection mask the same way, tinted over the model's visible faces.
    m_stats.draws = 0;
    m_stats.quads_drawn = 0;
    const bool ortho = scene.camera.ortho;
    // Draws the bricks of one part (0: all of them) with the transform of instance `index`.
    auto draw_part = [&](const ModelMeshes& meshes, u32 part, usize index, const model::Affine& m) {
        const model::Affine to_part = inverse(m); // face groups are culled in the part's own space
        const model::Vec3 e = to_part.point({eye.x, eye.y, eye.z});
        const model::Vec3 fw = to_part.vector({f_dir.x, f_dir.y, f_dir.z});
        ModelPush push{};
        push.instance = f.instances.address + index * sizeof(InstanceData);
        push.frame = f.frame_data.address;
        push.arena = meshes.arena_address();
        push.palette = f.palette.address;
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
                const bool visible = ortho ? (positive ? fw[axis] < 1e-4f : fw[axis] > -1e-4f)
                                           : (positive ? e[axis] > lo[axis] : e[axis] < lo[axis] + 32.0f);
                if (!visible) {
                    continue;
                }
                vkCmdDraw(cmd, n * 6, 1, d.face_start[face] * 6, 0);
                ++m_stats.draws;
                m_stats.quads_drawn += n;
            }
        }
    };
    auto draw_instances = [&](bool ghosts, VkPipeline pipeline) {
        if (!scene.model || !instances) {
            return;
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        for (usize i = 0; i < scene.instances.size(); ++i) {
            if (scene.instances[i].ghost == ghosts) {
                draw_part(m_meshes, scene.instances[i].part, i + 1, scene.instances[i].transform);
            }
        }
    };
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
    draw_instances(true, m_ghost_pipeline); // under the model: its own colours stay readable
    draw_instances(false, scene.xray ? m_xray_pipeline : m_model_pipeline);
    if (scene.model && instances && !m_selection_meshes.draws().empty()) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_select_pipeline);
        draw_part(m_selection_meshes, 0, 0, model::Affine{});
    }
    if (!scene.xray) {
        draw_grid();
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
    m_stats.cpu_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
}

bool Renderer::frame(Scene& scene, const Overlay* overlay, std::vector<u8>* capture_rgba) {
    if (!m_gpu.ready() || !m_window) {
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
    record_scene(f, scene, m_images[image], m_views[image], m_depth, m_extent);
    if (overlay && overlay->record) {
        VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        ca.imageView = m_views[image];
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, m_extent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &ca;
        image_barrier(f.cmd, m_images[image], VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        vkCmdBeginRendering(f.cmd, &ri);
        overlay->record(f.cmd, overlay->user);
        vkCmdEndRendering(f.cmd);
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

bool Renderer::ensure_readback(usize bytes, std::string* error) {
    if (m_readback.size >= bytes) {
        return true;
    }
    vkDeviceWaitIdle(m_gpu.device());
    m_readback.destroy(m_gpu);
    return m_readback.create(m_gpu, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, error, true);
}

void Renderer::read_rgba(usize bytes, std::vector<u8>* rgba) {
    m_readback.invalidate(m_gpu);
    rgba->resize(bytes);
    const u8* src = m_readback.mapped;
    const bool bgra = m_color_format == VK_FORMAT_B8G8R8A8_SRGB || m_color_format == VK_FORMAT_B8G8R8A8_UNORM;
    for (usize i = 0; i < bytes; i += 4) {
        (*rgba)[i + 0] = src[i + (bgra ? 2 : 0)];
        (*rgba)[i + 1] = src[i + 1];
        (*rgba)[i + 2] = src[i + (bgra ? 0 : 2)];
        (*rgba)[i + 3] = 255;
    }
}

bool Renderer::render_offscreen(Scene& scene, u32 width, u32 height, std::vector<u8>* rgba,
                                std::string* error) {
    if (!m_gpu.ready()) {
        *error = "the GPU is not ready";
        return false;
    }
    if (width == 0 || height == 0 || width > kMaxOffscreenSize || height > kMaxOffscreenSize) {
        *error = std::format("image size must be 1..{} pixels per side", kMaxOffscreenSize);
        return false;
    }
    const VkExtent2D extent{width, height};
    if (m_off_color.image == VK_NULL_HANDLE || m_off_color.extent.width != width ||
        m_off_color.extent.height != height) {
        vkDeviceWaitIdle(m_gpu.device());
        destroy_image(&m_off_color);
        destroy_image(&m_off_depth);
        if (!create_image(&m_off_color, m_color_format, extent,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, error) ||
            !create_image(&m_off_depth, kDepthFormat, extent, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                          VK_IMAGE_ASPECT_DEPTH_BIT, error)) {
            return false;
        }
    }
    const usize bytes = usize{width} * height * 4;
    if (!ensure_readback(bytes, error)) {
        return false;
    }
    Frame& f = begin_slot();
    record_scene(f, scene, m_off_color.image, m_off_color.view, m_off_depth, extent);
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
    read_rgba(bytes, rgba);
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
        f.instances.destroy(m_gpu);
        f = Frame{};
    }
    destroy_image(&m_off_color);
    destroy_image(&m_off_depth);
    m_readback.destroy(m_gpu);
    destroy_swapchain();
    if (m_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_gpu.instance(), m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
    m_gpu.destroy();
}

} // namespace vf::render
