#include "ui/game_ui_render.h"

#include "core/log.h"
#include "model/image.h"
#include "render/vk.h"

#include <algorithm>
#include <cstring>
#include <shaders/ui.spv.h>

namespace vf::ui {
namespace {

struct Push { // shaders/ui.slang
    f32 columns[4][4];
    VkDeviceAddress vertices, indices, texels;
    f32 offset[2], screen[2];
    u32 size[2];
    u32 sharp;
};
static_assert(sizeof(Push) <= 128);
static_assert(sizeof(Rml::Vertex) == 20);

constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

void premultiply(std::vector<u8>* rgba) {
    for (usize i = 0; i + 3 < rgba->size(); i += 4) {
        u8* p = rgba->data() + i;
        for (int c = 0; c < 3; ++c) {
            p[c] = static_cast<u8>((u32{p[c]} * p[3] + 127) / 255);
        }
    }
}

} // namespace

void UiRenderer::begin(u32 width, u32 height) {
    m_draws.clear();
    m_transforms.clear();
    m_transform = -1;
    m_scissor = false;
    m_width = width;
    m_height = height;
}

Rml::CompiledGeometryHandle UiRenderer::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                        Rml::Span<const int> indices) {
    Mesh m;
    m.vertices.assign(vertices.begin(), vertices.end());
    m.indices.assign(indices.begin(), indices.end());
    m.count = static_cast<u32>(indices.size());
    m_meshes.emplace(m_next, std::move(m));
    return m_next++;
}

void UiRenderer::RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                                Rml::TextureHandle texture) {
    m_draws.push_back({geometry, texture, translation.x, translation.y, m_scissor, m_region, m_transform});
}

void UiRenderer::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) {
    if (const auto it = m_meshes.find(geometry); it != m_meshes.end()) {
        drop(it->second.buffer);
        m_meshes.erase(it);
    }
}

Rml::TextureHandle UiRenderer::LoadTexture(Rml::Vector2i& size, const Rml::String& source) {
    Picture p;
    if (source.starts_with("model:")) {
        p.source = source; // made when it is drawn
        p.width = p.height = source.find(';') == source.npos ? kIconSide : kPortraitSide;
    } else if (source.starts_with("save:")) { // likewise
        p.source = source;
        p.width = 480;
        p.height = 270;
    } else {
        model::Image image;
        std::string error;
        if (!model::load_image(source, &image, &error)) {
            VF_WARN("ui", "{}", error);
            return 0;
        }
        p.width = static_cast<u32>(image.width);
        p.height = static_cast<u32>(image.height);
        p.rgba.resize(image.pixels.size() * 4);
        std::memcpy(p.rgba.data(), image.pixels.data(), p.rgba.size());
        premultiply(&p.rgba);
        p.sharp = true;
    }
    size = {static_cast<int>(p.width), static_cast<int>(p.height)};
    m_pictures.emplace(m_next, std::move(p));
    return m_next++;
}

Rml::TextureHandle UiRenderer::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i size) {
    Picture p;
    p.width = static_cast<u32>(size.x);
    p.height = static_cast<u32>(size.y);
    p.rgba.assign(source.begin(), source.end());
    m_pictures.emplace(m_next, std::move(p));
    return m_next++;
}

void UiRenderer::ReleaseTexture(Rml::TextureHandle texture) {
    if (const auto it = m_pictures.find(texture); it != m_pictures.end()) {
        drop(it->second.buffer);
        m_pictures.erase(it);
    }
}

void UiRenderer::SetTransform(const Rml::Matrix4f* transform) {
    m_transform = -1;
    if (transform) {
        m_transform = static_cast<i32>(m_transforms.size());
        m_transforms.push_back(*transform);
    }
}

void UiRenderer::drop(render::HostBuffer& b) {
    if (b.buffer != VK_NULL_HANDLE) {
        m_dropped.emplace_back(m_frame, b);
        b = {};
    }
}

bool UiRenderer::upload(render::HostBuffer* b, const void* a, usize a_bytes, const void* c, usize c_bytes,
                        std::string* error) {
    const render::Gpu& gpu = m_renderer->gpu();
    if (!b->create(gpu, a_bytes + c_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error)) {
        return false;
    }
    std::memcpy(b->mapped, a, a_bytes);
    if (c_bytes != 0) {
        std::memcpy(b->mapped + a_bytes, c, c_bytes);
    }
    b->flush(gpu, 0, a_bytes + c_bytes);
    return true;
}

bool UiRenderer::prepare(render::Renderer& r, std::string* error) {
    m_renderer = &r;
    ++m_frame;
    std::erase_if(m_dropped, [&](std::pair<u64, render::HostBuffer>& d) {
        if (d.first + render::kFramesInFlight + 1 >= m_frame) {
            return false;
        }
        d.second.destroy(r.gpu());
        return true;
    });
    if (m_pipeline == VK_NULL_HANDLE && !make_pipeline(error)) {
        return false;
    }
    for (const Draw& d : m_draws) {
        if (const auto it = m_meshes.find(d.mesh); it != m_meshes.end() && it->second.count != 0) {
            Mesh& m = it->second;
            if (m.buffer.buffer == VK_NULL_HANDLE &&
                !upload(&m.buffer, m.vertices.data(), m.vertices.size() * sizeof(Rml::Vertex),
                        m.indices.data(), m.indices.size() * sizeof(u32), error)) {
                return false;
            }
        }
        const auto it = m_pictures.find(d.picture);
        if (it == m_pictures.end() || it->second.buffer.buffer != VK_NULL_HANDLE || it->second.failed) {
            continue;
        }
        Picture& p = it->second;
        if (!p.source.empty() && p.rgba.empty()) {
            if (!m_load || !m_load(m_user, p.source, &p.width, &p.height, &p.rgba)) {
                VF_WARN("ui", "no picture '{}'", p.source);
                p.failed = true;
                continue;
            }
            premultiply(&p.rgba);
        }
        if (!upload(&p.buffer, p.rgba.data(), p.rgba.size(), nullptr, 0, error)) {
            return false;
        }
    }
    return true;
}

void UiRenderer::record(VkCommandBuffer cmd) {
    if (m_draws.empty() || m_pipeline == VK_NULL_HANDLE) {
        return;
    }
    const VkViewport view{0, 0, static_cast<f32>(m_width), static_cast<f32>(m_height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &view);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
    for (const Draw& d : m_draws) {
        const auto mesh = m_meshes.find(d.mesh);
        if (mesh == m_meshes.end() || mesh->second.buffer.buffer == VK_NULL_HANDLE) {
            continue;
        }
        const auto picture = m_pictures.find(d.picture);
        if (d.picture != 0 &&
            (picture == m_pictures.end() || picture->second.buffer.buffer == VK_NULL_HANDLE)) {
            continue; // a missing picture is no white box
        }
        const i32 w = static_cast<i32>(m_width), h = static_cast<i32>(m_height);
        VkRect2D area{{0, 0}, {m_width, m_height}};
        if (d.scissor) {
            const i32 x0 = std::clamp(d.region.Left(), 0, w), x1 = std::clamp(d.region.Right(), x0, w);
            const i32 y0 = std::clamp(d.region.Top(), 0, h), y1 = std::clamp(d.region.Bottom(), y0, h);
            area = {{x0, y0}, {static_cast<u32>(x1 - x0), static_cast<u32>(y1 - y0)}};
        }
        vkCmdSetScissor(cmd, 0, 1, &area);
        Push p{};
        if (d.transform >= 0) {
            std::memcpy(p.columns, m_transforms[static_cast<usize>(d.transform)].data(), sizeof(p.columns));
        } else {
            p.columns[0][0] = p.columns[1][1] = p.columns[2][2] = p.columns[3][3] = 1;
        }
        const Mesh& m = mesh->second;
        p.vertices = m.buffer.address;
        p.indices = m.buffer.address + m.vertices.size() * sizeof(Rml::Vertex);
        p.offset[0] = d.x;
        p.offset[1] = d.y;
        p.screen[0] = view.width;
        p.screen[1] = view.height;
        if (d.picture != 0) {
            p.texels = picture->second.buffer.address;
            p.size[0] = picture->second.width;
            p.size[1] = picture->second.height;
            p.sharp = picture->second.sharp ? 1 : 0;
        }
        vkCmdPushConstants(cmd, m_layout, kStages, 0, sizeof(p), &p);
        vkCmdDraw(cmd, m.count, 1, 0, 0);
    }
}

void UiRenderer::release_gpu() {
    if (!m_renderer) {
        return;
    }
    const render::Gpu& gpu = m_renderer->gpu();
    vkDeviceWaitIdle(gpu.device());
    for (auto& [id, m] : m_meshes) {
        m.buffer.destroy(gpu);
    }
    for (auto& [id, p] : m_pictures) {
        p.buffer.destroy(gpu);
    }
    for (auto& [frame, b] : m_dropped) {
        b.destroy(gpu);
    }
    m_dropped.clear();
    vkDestroyPipeline(gpu.device(), m_pipeline, nullptr);
    vkDestroyPipelineLayout(gpu.device(), m_layout, nullptr);
    m_pipeline = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_renderer = nullptr;
}

bool UiRenderer::make_pipeline(std::string* error) {
    const VkDevice dev = m_renderer->gpu().device();
    const VkPushConstantRange push{kStages, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &push;
    if (m_layout == VK_NULL_HANDLE && vkCreatePipelineLayout(dev, &li, nullptr, &m_layout) != VK_SUCCESS) {
        *error = "cannot create the pipeline layout of the game interface";
        return false;
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = shaders::k_ui_size;
    ci.pCode = reinterpret_cast<const u32*>(shaders::k_ui);
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev, &ci, nullptr, &module) != VK_SUCCESS) {
        *error = "cannot create the shader of the game interface";
        return false;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (u32 i = 0; i < 2; ++i) {
        stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[i].module = module;
        stages[i].pName = i == 0 ? "vs_main" : "fs_main";
    }
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState att{}; // premultiplied
    att.blendEnable = VK_TRUE;
    att.srcColorBlendFactor = att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    att.dstColorBlendFactor = att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                         VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &att;
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = states;
    const VkFormat color = m_renderer->color_format();
    VkPipelineRenderingCreateInfo target{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    target.colorAttachmentCount = 1;
    target.pColorAttachmentFormats = &color;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.pNext = &target;
    pi.stageCount = 2;
    pi.pStages = stages;
    pi.pVertexInputState = &vin;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &dyn;
    pi.layout = m_layout;
    const VkResult r = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pi, nullptr, &m_pipeline);
    vkDestroyShaderModule(dev, module, nullptr);
    if (r != VK_SUCCESS) {
        *error = std::string("pipeline of the game interface: ") + render::vk_result_name(r);
        return false;
    }
    return true;
}

} // namespace vf::ui
