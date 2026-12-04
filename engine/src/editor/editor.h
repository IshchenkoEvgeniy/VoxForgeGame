#pragma once

#include "app/viewport.h"
#include "core/types.h"
#include "platform/window.h"
#include "ui/ui.h"

#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

// The model editor's interface (phase 3 E2; chapter 11, "Функции", ADR-034): docked panels around
// the 3D viewport, menus, hotkeys, notifications. The editor only shows state and turns the
// person's actions into commands (source "user"): everything it does an agent can do through RPC,
// and every action lands in the command journal and the model history.
namespace vf::editor {

class Editor {
  public:
    bool init(VfEngine& e, std::string* error);
    void shutdown();

    // One frame of the interface: menus, panels and hotkeys; passes the rest of the input to the
    // viewport and sets its rectangle (the central area between the panels).
    void frame(VfEngine& e, const platform::WindowEvents& ev);
    render::Overlay overlay() { return m_ui.overlay(); }

    // The window's close button: asks about unsaved models first; quit() becomes true when the
    // editor may close.
    void request_quit(VfEngine& e);
    bool quit() const { return m_quit; }
    // Inside frame() (a command run from a panel must not start another interface frame).
    bool in_frame() const { return m_in_frame; }

    // Runs a command as the person at the window (history source "user"). Errors become a
    // notification and a log warning. `result`: the command's JSON result.
    bool run(VfEngine& e, std::string_view name, std::string_view params_json, std::string* result = nullptr);
    void notify(std::string text, bool error);
    const char* tr(const char* english) const { return m_ui.tr(english); }

  private:
    friend struct SettingsAccess; // ImGui ini handler (editor.cpp)
    // Pending action after the "unsaved changes" question.
    enum class Pending : u8 { None, Quit, Close };
    enum DialogTag : u32 { kDialogOpen = 1, kDialogSaveAs, kDialogImport, kDialogExport };

    void dockspace(VfEngine& e);
    void build_default_layout(u32 dock_id);
    void main_menu(VfEngine& e);
    void status_bar(VfEngine& e);
    void hotkeys(VfEngine& e, const platform::WindowEvents& ev);
    void viewport_hover(VfEngine& e, const platform::WindowEvents& ev);
    void outliner(VfEngine& e);
    void part_rows(VfEngine& e, u32 doc, u32 parent, int depth);
    void properties(VfEngine& e);
    void palette(VfEngine& e);
    void history(VfEngine& e);
    void settings_window();
    void about_window();
    void notifications();
    void unsaved_modal(VfEngine& e);
    void dialog_results(VfEngine& e);

    void new_model(VfEngine& e);
    void open_dialog(bool import_vox);
    void save(VfEngine& e, u32 doc, bool save_as);
    void export_dialog(VfEngine& e);
    void close_model(VfEngine& e, u32 doc);
    void undo(VfEngine& e, bool redo, u64 steps = 1);
    void register_settings();
    void apply_language();

    ui::Ui m_ui;
    platform::Window* m_window = nullptr;
    u32 m_dock_id = 0;
    bool m_reset_layout = false;

    // Panels shown (View menu; kept in the settings).
    bool m_show_outliner = true, m_show_properties = true, m_show_palette = true, m_show_history = true;
    bool m_show_settings = false, m_show_about = false, m_show_demo = false;

    u32 m_color = 1; // current palette colour (tools, E2.2)
    ViewportHit m_hover;
    bool m_drag_view = false; // a mouse drag that began in the viewport keeps going to it

    u32 m_rename_part = 0; // part being renamed in the outliner (0: none)
    char m_rename_buf[128] = {};
    u32 m_shown_doc = 0;  // the tab the outliner showed last frame
    u32 m_edit_color = 0; // palette entry in the colour editor popup
    f32 m_edit_rgb[3] = {};
    IVec3 m_offset_edit{}; // properties: the offset being dragged
    u32 m_offset_part = 0;
    bool m_offset_dragging = false;

    Pending m_pending = Pending::None;
    u32 m_pending_doc = 0;
    bool m_open_unsaved = false;
    bool m_close_after_save = false; // Save As of a closing model: close it when saved
    u32 m_dialog_doc = 0;            // the model a save or export dialog is for
    bool m_quit = false;
    bool m_in_frame = false;

    struct Notification {
        std::string text;
        bool error = false;
        u64 until_ns = 0;
    };
    static constexpr usize kMaxNotifications = 6;
    std::vector<Notification> m_notes;

    // Window titles with stable ids (translated part + "###id"), rebuilt when the language changes.
    std::string m_title_outliner, m_title_properties, m_title_palette, m_title_history, m_title_settings,
        m_title_about;
    std::string m_language_setting = "ru";
    f32 m_scale_setting = 1.0f;
};

} // namespace vf::editor
