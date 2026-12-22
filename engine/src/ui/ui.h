#pragma once

#include "core/types.h"
#include "render/renderer.h"
#include "ui/i18n.h"

#include <string>
#include <string_view>

namespace vf::platform {
struct Window;
}

// Dear ImGui (docking branch) over SDL3 and the Vulkan renderer (phase 3 E2; chapter 11,
// ADR-026, ADR-034). One interface per window: the editor builds its panels between begin_frame
// and end_frame, the renderer draws them over the scene through overlay(). ImGui keeps its
// context in a library global (GImGui): the one exception to P8 here, owned by this object.
namespace vf::ui {

// Colour themes of the interface (E2.4). The viewport keeps its own colours.
enum class Theme : u8 { Dark, Light, Contrast };
const char* theme_code(Theme t); // "dark", "light", "contrast"
bool theme_from_code(std::string_view code, Theme* out);

class Ui {
  public:
    Ui() = default;
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;
    ~Ui() { shutdown(); }

    // `ini_path`: where ImGui keeps window positions and the dock layout (UTF-8).
    bool init(platform::Window* window, render::Renderer& renderer, std::string ini_path, std::string* error);
    void shutdown();
    bool ready() const { return m_ready; }

    void begin_frame();
    void end_frame(); // ImGui::Render: the draw data for overlay()
    // Records the last end_frame's draw data (render::Renderer::frame calls it).
    render::Overlay overlay();

    // The interface wants the mouse / keyboard this frame: the viewport and hotkeys ignore them.
    bool wants_mouse() const;
    bool wants_keyboard() const;

    // Interface scale (1 = 100%): fonts and spacing; applied at the next begin_frame.
    void set_scale(f32 scale);
    f32 scale() const { return m_scale; }
    void set_theme(Theme theme); // applied at the next begin_frame
    Theme theme() const { return m_theme; }

    Translator& i18n() { return m_i18n; }
    const char* tr(const char* english) const { return m_i18n.tr(english); }

  private:
    void apply_style();
    static void record(VkCommandBuffer cmd, void* user);

    bool m_ready = false;
    platform::Window* m_window = nullptr;
    render::Renderer* m_renderer = nullptr;
    std::string m_ini_path;
    f32 m_scale = 1.0f;
    Theme m_theme = Theme::Dark;
    bool m_style_dirty = true;
    bool m_has_draw_data = false;
    VkFormat m_color_format = VK_FORMAT_UNDEFINED;
    Translator m_i18n;
};

} // namespace vf::ui
