#include "ui/ui.h"

#include "core/log.h"
#include "platform/window.h"
#include "render/vk.h"

#include <SDL3/SDL.h>
#include <embed/noto_sans.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <shaders/imgui.spv.h>

namespace vf::ui {
namespace {

constexpr f32 kBaseFontSize = 16.0f;

void check_vk(VkResult r) {
    if (r != VK_SUCCESS) {
        VF_ERROR("ui", "Dear ImGui Vulkan backend: {}", render::vk_result_name(r));
    }
}

void forward_event(const void* event, void* /*user*/) {
    ImGui_ImplSDL3_ProcessEvent(static_cast<const SDL_Event*>(event));
}

// Dark theme close to Blender's: neutral greys, a blue accent for the active item.
void dark_theme(ImGuiStyle& s) {
    ImGui::StyleColorsDark(&s);
    ImVec4* c = s.Colors;
    const ImVec4 bg{0.19f, 0.19f, 0.19f, 1.0f};
    const ImVec4 panel{0.16f, 0.16f, 0.16f, 1.0f};
    const ImVec4 widget{0.27f, 0.27f, 0.27f, 1.0f};
    const ImVec4 hover{0.33f, 0.33f, 0.33f, 1.0f};
    const ImVec4 accent{0.28f, 0.45f, 0.70f, 1.0f};
    const ImVec4 accent_hi{0.34f, 0.52f, 0.80f, 1.0f};
    c[ImGuiCol_WindowBg] = bg;
    c[ImGuiCol_ChildBg] = bg;
    c[ImGuiCol_PopupBg] = ImVec4{0.13f, 0.13f, 0.13f, 0.98f};
    c[ImGuiCol_MenuBarBg] = panel;
    c[ImGuiCol_TitleBg] = panel;
    c[ImGuiCol_TitleBgActive] = panel;
    c[ImGuiCol_TitleBgCollapsed] = panel;
    c[ImGuiCol_Border] = ImVec4{0.10f, 0.10f, 0.10f, 1.0f};
    c[ImGuiCol_FrameBg] = widget;
    c[ImGuiCol_FrameBgHovered] = hover;
    c[ImGuiCol_FrameBgActive] = hover;
    c[ImGuiCol_Button] = widget;
    c[ImGuiCol_ButtonHovered] = hover;
    c[ImGuiCol_ButtonActive] = accent;
    c[ImGuiCol_Header] = ImVec4{0.28f, 0.45f, 0.70f, 0.55f};
    c[ImGuiCol_HeaderHovered] = ImVec4{0.28f, 0.45f, 0.70f, 0.75f};
    c[ImGuiCol_HeaderActive] = accent;
    c[ImGuiCol_CheckMark] = accent_hi;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accent_hi;
    c[ImGuiCol_Tab] = panel;
    c[ImGuiCol_TabHovered] = hover;
    c[ImGuiCol_TabSelected] = bg;
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed] = panel;
    c[ImGuiCol_TabDimmedSelected] = bg;
    c[ImGuiCol_DockingPreview] = ImVec4{0.28f, 0.45f, 0.70f, 0.6f};
    c[ImGuiCol_DockingEmptyBg] = ImVec4{0, 0, 0, 0};
    c[ImGuiCol_Separator] = ImVec4{0.10f, 0.10f, 0.10f, 1.0f};
    s.WindowRounding = 0;
    s.FrameRounding = 3;
    s.GrabRounding = 3;
    s.TabRounding = 3;
    s.PopupRounding = 3;
    s.ScrollbarRounding = 3;
    s.WindowBorderSize = 1;
    s.FrameBorderSize = 0;
    s.WindowPadding = ImVec2{8, 8};
    s.FramePadding = ImVec2{6, 4};
    s.ItemSpacing = ImVec2{6, 5};
}

// Light theme: light greys, the same blue accent.
void light_theme(ImGuiStyle& s) {
    dark_theme(s); // sizes and rounding
    ImGui::StyleColorsLight(&s);
    ImVec4* c = s.Colors;
    const ImVec4 bg{0.86f, 0.86f, 0.86f, 1.0f};
    const ImVec4 panel{0.78f, 0.78f, 0.78f, 1.0f};
    const ImVec4 widget{0.95f, 0.95f, 0.95f, 1.0f};
    const ImVec4 hover{1.0f, 1.0f, 1.0f, 1.0f};
    const ImVec4 accent{0.28f, 0.45f, 0.70f, 1.0f};
    c[ImGuiCol_WindowBg] = bg;
    c[ImGuiCol_ChildBg] = bg;
    c[ImGuiCol_PopupBg] = ImVec4{0.93f, 0.93f, 0.93f, 0.98f};
    c[ImGuiCol_MenuBarBg] = panel;
    c[ImGuiCol_TitleBg] = panel;
    c[ImGuiCol_TitleBgActive] = panel;
    c[ImGuiCol_TitleBgCollapsed] = panel;
    c[ImGuiCol_Border] = ImVec4{0.60f, 0.60f, 0.60f, 1.0f};
    c[ImGuiCol_FrameBg] = widget;
    c[ImGuiCol_FrameBgHovered] = hover;
    c[ImGuiCol_FrameBgActive] = hover;
    c[ImGuiCol_Button] = ImVec4{0.80f, 0.80f, 0.80f, 1.0f};
    c[ImGuiCol_ButtonHovered] = ImVec4{0.90f, 0.90f, 0.90f, 1.0f};
    c[ImGuiCol_ButtonActive] = ImVec4{0.55f, 0.68f, 0.88f, 1.0f};
    c[ImGuiCol_Header] = ImVec4{0.28f, 0.45f, 0.70f, 0.35f};
    c[ImGuiCol_HeaderHovered] = ImVec4{0.28f, 0.45f, 0.70f, 0.50f};
    c[ImGuiCol_HeaderActive] = ImVec4{0.28f, 0.45f, 0.70f, 0.65f};
    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_Tab] = panel;
    c[ImGuiCol_TabHovered] = hover;
    c[ImGuiCol_TabSelected] = bg;
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed] = panel;
    c[ImGuiCol_TabDimmedSelected] = bg;
    c[ImGuiCol_DockingPreview] = ImVec4{0.28f, 0.45f, 0.70f, 0.6f};
    c[ImGuiCol_DockingEmptyBg] = ImVec4{0, 0, 0, 0};
    c[ImGuiCol_Separator] = ImVec4{0.60f, 0.60f, 0.60f, 1.0f};
}

// High contrast: black panels, white text, a yellow accent and visible borders.
void contrast_theme(ImGuiStyle& s) {
    dark_theme(s);
    ImVec4* c = s.Colors;
    const ImVec4 black{0.0f, 0.0f, 0.0f, 1.0f};
    const ImVec4 widget{0.12f, 0.12f, 0.12f, 1.0f};
    const ImVec4 hover{0.25f, 0.25f, 0.25f, 1.0f};
    const ImVec4 accent{1.0f, 0.80f, 0.0f, 1.0f};
    const ImVec4 accent_dim{1.0f, 0.80f, 0.0f, 0.45f};
    c[ImGuiCol_Text] = ImVec4{1, 1, 1, 1};
    c[ImGuiCol_TextDisabled] = ImVec4{0.75f, 0.75f, 0.75f, 1.0f};
    c[ImGuiCol_WindowBg] = black;
    c[ImGuiCol_ChildBg] = black;
    c[ImGuiCol_PopupBg] = black;
    c[ImGuiCol_MenuBarBg] = black;
    c[ImGuiCol_TitleBg] = black;
    c[ImGuiCol_TitleBgActive] = black;
    c[ImGuiCol_TitleBgCollapsed] = black;
    c[ImGuiCol_Border] = ImVec4{0.85f, 0.85f, 0.85f, 1.0f};
    c[ImGuiCol_FrameBg] = widget;
    c[ImGuiCol_FrameBgHovered] = hover;
    c[ImGuiCol_FrameBgActive] = hover;
    c[ImGuiCol_Button] = widget;
    c[ImGuiCol_ButtonHovered] = hover;
    c[ImGuiCol_ButtonActive] = accent_dim;
    c[ImGuiCol_Header] = accent_dim;
    c[ImGuiCol_HeaderHovered] = ImVec4{1.0f, 0.80f, 0.0f, 0.6f};
    c[ImGuiCol_HeaderActive] = accent_dim;
    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab] = accent;
    c[ImGuiCol_SliderGrabActive] = accent;
    c[ImGuiCol_Tab] = black;
    c[ImGuiCol_TabSelected] = widget;
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed] = black;
    c[ImGuiCol_TabDimmedSelected] = widget;
    c[ImGuiCol_Separator] = ImVec4{0.85f, 0.85f, 0.85f, 1.0f};
    c[ImGuiCol_NavCursor] = accent;
    s.FrameBorderSize = 1;
}

} // namespace

const char* theme_code(Theme t) {
    return t == Theme::Light ? "light" : t == Theme::Contrast ? "contrast" : "dark";
}

bool theme_from_code(std::string_view code, Theme* out) {
    for (const Theme t : {Theme::Dark, Theme::Light, Theme::Contrast}) {
        if (code == theme_code(t)) {
            *out = t;
            return true;
        }
    }
    return false;
}

bool Ui::init(platform::Window* window, render::Renderer& renderer, std::string ini_path,
              std::string* error) {
    m_window = window;
    m_renderer = &renderer;
    m_ini_path = std::move(ini_path);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.IniFilename = m_ini_path.c_str();
    io.ConfigWindowsMoveFromTitleBarOnly = true;

    // The font comes from static data: the atlas must not free it.
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    std::snprintf(fc.Name, sizeof(fc.Name), "Noto Sans");
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(fonts::k_noto_sans),
                                   static_cast<int>(fonts::k_noto_sans_size), kBaseFontSize, &fc);

    if (!ImGui_ImplSDL3_InitForVulkan(static_cast<SDL_Window*>(platform::window_native(window)))) {
        *error = "Dear ImGui: SDL3 backend init failed";
        ImGui::DestroyContext();
        return false;
    }
    const render::Gpu& gpu = renderer.gpu();
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = gpu.instance();
    info.PhysicalDevice = gpu.physical();
    info.Device = gpu.device();
    info.QueueFamily = gpu.queue_family();
    info.Queue = gpu.queue();
    info.DescriptorPoolSize = 64; // font atlas and future previews (icons, thumbnails)
    info.MinImageCount = 2;
    info.ImageCount = std::max(2u, renderer.image_count());
    info.UseDynamicRendering = true;

    m_color_format = renderer.color_format(); // the backend keeps a pointer to it
    info.PipelineInfoMain.PipelineRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    info.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &m_color_format;
    info.CheckVkResultFn = check_vk;
    // sRGB swapchain: ImGui's sRGB colours are linearised in our fragment shader (imgui.slang).
    info.CustomShaderFragCreateInfo = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.CustomShaderFragCreateInfo.codeSize = shaders::k_imgui_size;
    info.CustomShaderFragCreateInfo.pCode = reinterpret_cast<const u32*>(shaders::k_imgui);
    if (!ImGui_ImplVulkan_Init(&info)) {
        *error = "Dear ImGui: Vulkan backend init failed";
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    platform::window_set_event_hook(window, forward_event, nullptr);
    m_ready = true;
    m_style_dirty = true;
    return true;
}

void Ui::shutdown() {
    if (!m_ready) {
        return;
    }
    platform::window_set_event_hook(m_window, nullptr, nullptr);
    vkDeviceWaitIdle(m_renderer->gpu().device());
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    m_ready = false;
}

void Ui::apply_style() {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    switch (m_theme) {
    case Theme::Light:
        light_theme(s);
        break;
    case Theme::Contrast:
        contrast_theme(s);
        break;
    default:
        dark_theme(s);
        break;
    }
    s.ScaleAllSizes(m_scale);
    s.FontScaleMain = m_scale;
    m_style_dirty = false;
}

void Ui::set_scale(f32 scale) {
    scale = std::clamp(scale, 0.5f, 3.0f);
    if (scale != m_scale) {
        m_scale = scale;
        m_style_dirty = true;
    }
}

void Ui::set_theme(Theme theme) {
    if (theme != m_theme) {
        m_theme = theme;
        m_style_dirty = true;
    }
}

void Ui::begin_frame() {
    if (m_style_dirty) {
        apply_style();
    }
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void Ui::end_frame() {
    ImGui::Render();
    m_has_draw_data = true;
}

void Ui::record(VkCommandBuffer cmd, void* user) {
    auto* self = static_cast<Ui*>(user);
    if (!self->m_has_draw_data) {
        return;
    }
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
    self->m_has_draw_data = false;
}

render::Overlay Ui::overlay() {
    return render::Overlay{&Ui::record, this};
}

bool Ui::wants_mouse() const {
    return m_ready && ImGui::GetIO().WantCaptureMouse;
}

bool Ui::wants_keyboard() const {
    return m_ready && ImGui::GetIO().WantCaptureKeyboard;
}

} // namespace vf::ui
