#include "editor/editor.h"

#include "app/engine.h"
#include "command/commands.h"
#include "core/json.h"
#include "core/log.h"
#include "editor/json.h"
#include "model/tri_mesh.h"
#include "platform/platform.h"
#include "render/renderer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

constexpr platform::FileFilter kModelFilters[] = {{"VoxForge model (*.vfmodel.toml)", "toml"}};
constexpr platform::FileFilter kOpenFilters[] = {
    {"VoxForge, Blockbench, MagicaVoxel", "toml;bbmodel;json;vox"}};
constexpr platform::FileFilter kImportFilters[] = {{"3D (*.vox, *.glb, *.gltf, *.obj)", "vox;glb;gltf;obj"}};
constexpr platform::FileFilter kExportFilters[] = {{"glTF 2.0 (*.glb)", "glb"},
                                                   {"glTF 2.0 + JSON (*.gltf)", "gltf"},
                                                   {"Wavefront (*.obj)", "obj"},
                                                   {"MagicaVoxel (*.vox)", "vox"}};
constexpr platform::FileFilter kImageFilters[] = {{"PNG, JPEG", "png;jpg;jpeg"}};
constexpr u64 kNotificationNs = 5'000'000'000ull;

bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// "x", "x.toml", "x.vfmodel" -> "x.vfmodel.toml".
std::string model_path(std::string path) {
    if (ends_with(path, ".vfmodel.toml")) {
        return path;
    }
    if (ends_with(path, ".toml")) {
        path.resize(path.size() - 5);
    }
    if (ends_with(path, ".vfmodel")) {
        path.resize(path.size() - 8);
    }
    return path + ".vfmodel.toml";
}

// ---- persistent settings: a [VoxForge][Editor] section of the ImGui ini file ----

void* settings_open(ImGuiContext*, ImGuiSettingsHandler* h, const char* name) {
    return std::strcmp(name, "Editor") == 0 ? h->UserData : nullptr;
}

} // namespace

// Settings read/write need the editor's private fields.
struct SettingsAccess {
    static void read_line(ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
        auto* ed = static_cast<Editor*>(entry);
        char text[16] = {};
        float f = 0;
        int i = 0;
        if (std::sscanf(line, "language=%15s", text) == 1) {
            ed->m_language_setting = text;
        } else if (std::sscanf(line, "scale=%f", &f) == 1) {
            ed->m_scale_setting = f;
        } else if (std::sscanf(line, "outliner=%d", &i) == 1) {
            ed->m_show_outliner = i != 0;
        } else if (std::sscanf(line, "properties=%d", &i) == 1) {
            ed->m_show_properties = i != 0;
        } else if (std::sscanf(line, "palette=%d", &i) == 1) {
            ed->m_show_palette = i != 0;
        } else if (std::sscanf(line, "tools=%d", &i) == 1) {
            ed->m_show_tools = i != 0;
        } else if (std::sscanf(line, "history=%d", &i) == 1) {
            ed->m_show_history = i != 0;
        } else if (std::sscanf(line, "timeline=%d", &i) == 1) {
            ed->m_show_timeline = i != 0;
        } else if (std::sscanf(line, "curves=%d", &i) == 1) {
            ed->m_tl_curves = i != 0;
        } else if (std::sscanf(line, "auto_key=%d", &i) == 1) {
            ed->m_auto_key = i != 0;
        } else if (std::sscanf(line, "theme=%15s", text) == 1) {
            ed->m_theme_setting = text;
        } else if (std::sscanf(line, "command_tooltips=%d", &i) == 1) {
            ed->m_cmd_tooltips = i != 0;
        } else if (std::strncmp(line, "library=", 8) == 0) {
            ed->m_library.folder = line + 8;
        } else if (std::strncmp(line, "plan=", 5) == 0) {
            ed->m_plan.last_path = line + 5;
        } else if (std::strncmp(line, "wiki=", 5) == 0) {
            ed->m_wiki.last_path = line + 5;
        } else if (std::strncmp(line, "stages=", 7) == 0) {
            ed->m_stages.last_path = line + 7;
        } else if (std::strncmp(line, "board=", 6) == 0) {
            ed->m_board.last_path = line + 6;
        } else if (std::sscanf(line, "wiki_tiles=%d", &i) == 1) {
            ed->m_wiki.tiles = i != 0;
        } else if (std::sscanf(line, "sounds=%d", &i) == 1) {
            ed->m_show_sounds = i != 0;
        } else if (std::sscanf(line, "show_library=%d", &i) == 1) {
            ed->m_show_library = i != 0;
        } else if (std::sscanf(line, "autosave_minutes=%d", &i) == 1) {
            ed->m_autosave_min = std::clamp(i, 0, 60);
        }
    }
    static void apply_all(ImGuiContext*, ImGuiSettingsHandler* h) {
        auto* ed = static_cast<Editor*>(h->UserData);
        ed->apply_language();
        ed->m_ui.set_scale(ed->m_scale_setting);
        ui::Theme theme = ui::Theme::Dark;
        if (!ui::theme_from_code(ed->m_theme_setting, &theme)) {
            ed->m_theme_setting = "dark";
        }
        ed->m_ui.set_theme(theme);
    }
    static void write_all(ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buf) {
        auto* ed = static_cast<Editor*>(h->UserData);
        buf->appendf("[%s][Editor]\n", h->TypeName);
        buf->appendf("language=%s\n", ed->m_language_setting.c_str());
        buf->appendf("scale=%.2f\n", ed->m_ui.scale());
        buf->appendf("theme=%s\n", ui::theme_code(ed->m_ui.theme()));
        buf->appendf("command_tooltips=%d\n", ed->m_cmd_tooltips ? 1 : 0);
        buf->appendf("autosave_minutes=%d\n", ed->m_autosave_min);
        buf->appendf("timeline=%d\ncurves=%d\nauto_key=%d\n", ed->m_show_timeline ? 1 : 0,
                     ed->m_tl_curves ? 1 : 0, ed->m_auto_key ? 1 : 0);
        buf->appendf("tools=%d\n", ed->m_show_tools ? 1 : 0);
        buf->appendf("sounds=%d\n", ed->m_show_sounds ? 1 : 0);
        buf->appendf("library=%s\nshow_library=%d\n", ed->m_library.folder.c_str(),
                     ed->m_show_library ? 1 : 0);
        buf->appendf("plan=%s\nwiki=%s\nboard=%s\nstages=%s\n", ed->m_plan.last_path.c_str(),
                     ed->m_wiki.last_path.c_str(), ed->m_board.last_path.c_str(),
                     ed->m_stages.last_path.c_str());
        buf->appendf("wiki_tiles=%d\n", ed->m_wiki.tiles ? 1 : 0);
        buf->appendf("outliner=%d\nproperties=%d\npalette=%d\nhistory=%d\n\n", ed->m_show_outliner ? 1 : 0,
                     ed->m_show_properties ? 1 : 0, ed->m_show_palette ? 1 : 0, ed->m_show_history ? 1 : 0);
    }
};

bool Editor::init(VfEngine& e, std::string* error) {
    m_window = e.window;
    if (!m_ui.init(e.window, *e.renderer, platform::user_config_dir() + "editor.ini", error)) {
        return false;
    }
    register_settings();
    apply_language();
    m_keymap_path = platform::user_config_dir() + "keymap.toml";
    load_keymap();
    m_autosave.init(platform::user_config_dir() + "autosave/", platform::process_id(), &e.jobs);
    m_recovery = m_autosave.find_recoverable();
    m_open_recovery = !m_recovery.empty();
    if (m_open_recovery) {
        VF_INFO("editor", "{} model copies left by a crash in {}", m_recovery.size(), m_autosave.dir());
    }
    return true;
}

void Editor::shutdown() {
    m_autosave.shutdown(); // a clean exit: the copies are not needed
    if (m_ui.ready()) {
        ImGui::SaveIniSettingsToDisk(ImGui::GetIO().IniFilename);
    }
    m_ui.shutdown();
}

void Editor::register_settings() {
    ImGuiSettingsHandler h;
    h.TypeName = "VoxForge";
    h.TypeHash = ImHashStr("VoxForge");
    h.ReadOpenFn = settings_open;
    h.ReadLineFn = SettingsAccess::read_line;
    h.ApplyAllFn = SettingsAccess::apply_all;
    h.WriteAllFn = SettingsAccess::write_all;
    h.UserData = this;
    ImGui::AddSettingsHandler(&h);
}

void Editor::apply_language() {
    ui::Language lang = ui::Language::Russian;
    if (!ui::language_from_code(m_language_setting, &lang)) {
        m_language_setting = "ru";
    }
    m_ui.i18n().set_language(lang);
    m_title_tools = std::string(tr("Tools")) + "###tools";
    m_title_outliner = std::string(tr("Outliner")) + "###outliner";
    m_title_properties = std::string(tr("Properties")) + "###properties";
    m_title_palette = std::string(tr("Palette")) + "###palette";
    m_title_history = std::string(tr("History")) + "###history";
    m_title_settings = std::string(tr("Settings")) + "###settings";
    m_title_about = std::string(tr("About VoxForge")) + "###about";
    m_title_timeline = std::string(tr("Timeline")) + "###timeline";
    m_title_form = std::string(tr("Command")) + "###cmdform";
}

bool Editor::run(VfEngine& e, std::string_view name, std::string_view params_json, std::string* result,
                 std::string* error_out) {
    yyjson_doc* doc = yyjson_read(params_json.data(), params_json.size(), 0);
    JsonWriter out;
    std::string error;
    const VfResult r =
        execute_command(e, "user", name, doc ? yyjson_doc_get_root(doc) : nullptr, out, &error);
    yyjson_doc_free(doc);
    if (r != VF_OK) {
        VF_WARN("editor", "{} failed: {}", name, error);
        notify(std::format("{}: {}", name, error), true);
        if (error_out) {
            *error_out = error;
        }
        return false;
    }
    if (result) {
        *result = out.str();
    }
    remember_repeat(name, params_json);
    return true;
}

void Editor::notify(std::string text, bool error) {
    if (m_notes.size() == kMaxNotifications) {
        m_notes.erase(m_notes.begin());
    }
    m_notes.push_back({std::move(text), error, platform::now_ns() + kNotificationNs});
}

// ---- frame ----

void Editor::frame(VfEngine& e, const platform::WindowEvents& ev) {
    dialog_results(e);
    m_in_frame = true;
    m_frame_ev = &ev;
    // In Pose mode Space and the arrows run the clip: they must not press the focused button too.
    ImGuiIO& nav = ImGui::GetIO();
    nav.ConfigFlags = m_pose_mode ? nav.ConfigFlags & ~ImGuiConfigFlags_NavEnableKeyboard
                                  : nav.ConfigFlags | ImGuiConfigFlags_NavEnableKeyboard;
    m_ui.begin_frame();
    if (e.view.pose != m_pose_mode && m_modal == kModalNone && !m_stroke) {
        set_pose_mode(e, e.view.pose); // an agent showed a clip, or put the parts at rest
    }

    if ((stand_active(e) || boxes_active(e)) &&
        (m_object_mode || m_pose_mode)) { // blocks have neither parts nor bones
        set_pose_mode(e, false);
        set_mode(e, false);
    }

    main_menu(e);
    status_bar(e);
    const bool page = page_shown(e) && m_modal == kModalNone; // the plan or the encyclopedia
    dockspace(e, page);
    if (page) {
        if (m_stroke) {
            finish_stroke(e);
        }
        if (e.stages.shown) {
            stages_page(e);
        } else if (e.board.shown) {
            board_page(e);
        } else if (e.wiki.shown) {
            wiki_page(e);
        } else {
            plan_page(e);
        }
    }
    if (!page && m_show_tools) {
        tools_panel(e);
    }
    if (!page && m_show_outliner) {
        outliner(e);
    }
    if (!page && m_show_properties) {
        properties(e);
    }
    if (!page && m_show_palette) {
        palette(e);
    }
    if (!page && m_show_history) {
        history(e);
    }
    if (!page && m_show_sounds) {
        sounds_panel(e);
    }
    if (!page && m_show_library) {
        library(e);
    }
    if (!page && m_show_timeline && m_pose_mode) {
        timeline(e);
    } else {
        m_tl_hovered = false;
        m_tl_drag = TimelineDrag::None;
    }
    if (!page && m_focus_properties > 0) { // a new default layout shows the Properties tab, not History
        --m_focus_properties;
        ImGui::SetWindowFocus(m_title_properties.c_str());
    }
    if (m_show_settings) {
        settings_window(e);
    }
    command_form(e);
    if (m_show_about) {
        about_window();
    }
    if (m_show_demo) {
        ImGui::ShowDemoWindow(&m_show_demo);
    }
    unsaved_modal(e);
    recovery_window(e);
    notifications();
    const bool capturing = m_capture_action != Action::None;
    if (capturing) {
        capture_key(ev); // Settings > Keys waits for a key: it is not a hotkey
    } else {
        hotkeys(e, ev);
    }
    command_search(e);
    add_menu(e);
    if (!m_stroke && m_modal == kModalNone) { // not in the middle of a gesture
        m_autosave.set_interval_minutes(static_cast<u32>(m_autosave_min));
        m_autosave.update(e.models, platform::now_ns());
    }

    if (page) { // it covers the viewport
        m_hover = ViewportHit{};
        m_drag_view = false;
        m_ui.end_frame();
        m_in_frame = false;
        m_frame_ev = nullptr;
        return;
    }

    // The viewport: the central area between the panels, in drawable pixels.
    const ImGuiIO& io = nav;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (const ImGuiDockNode* c = ImGui::DockBuilderGetCentralNode(m_dock_id)) {
        const f32 sx = io.DisplayFramebufferScale.x, sy = io.DisplayFramebufferScale.y;
        e.view.rect_x = static_cast<i32>((c->Pos.x - vp->Pos.x) * sx);
        e.view.rect_y = static_cast<i32>((c->Pos.y - vp->Pos.y) * sy);
        e.view.rect_w = static_cast<u32>(std::max(1.0f, c->Size.x * sx));
        e.view.rect_h = static_cast<u32>(std::max(1.0f, c->Size.y * sy));
    }
    const f32 mx = ev.mouse_x - static_cast<f32>(e.view.rect_x);
    const f32 my = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    const bool in_rect =
        mx >= 0 && my >= 0 && mx < static_cast<f32>(e.view.rect_w) && my < static_cast<f32>(e.view.rect_h);
    const bool over_view = in_rect && !io.WantCaptureMouse;
    const bool any_down = ev.left || ev.middle || ev.right;
    if (!any_down) {
        m_drag_view = false;
    } else if (over_view) {
        m_drag_view = true;
    }
    platform::WindowEvents view_ev = ev;
    if (!over_view && !m_drag_view) {
        view_ev.mouse_dx = view_ev.mouse_dy = 0;
        view_ev.left = view_ev.middle = view_ev.right = false;
    }
    if (!over_view) {
        view_ev.wheel = 0;
    }
    if (io.WantTextInput || m_modal != kModalNone || capturing) {
        view_ev.key_count = 0; // a modal transform owns the keys (digits, X/Y/Z, Enter, Esc)
    }
    if (m_modal != kModalNone) {
        view_ev.left = view_ev.right = false; // and the buttons: LMB confirms, RMB cancels
    }
    viewport_input(e, view_ev, static_cast<f32>(e.view.rect_h));
    if (over_view) {
        viewport_hover(e, ev);
    } else {
        m_hover = ViewportHit{};
    }
    platform::WindowEvents tool_ev = ev;
    if (m_modal == kModalNone && axis_gizmo(e, ev, over_view)) {
        tool_ev.left_pressed = false; // the click went to the gizmo
    }
    if (stand_active(e) && !m_stroke && m_modal == kModalNone) {
        stand_input(e, tool_ev, over_view);
        stand_overlay(e);
    } else if (boxes_active(e) && !m_stroke && m_modal == kModalNone) {
        box_input(e, tool_ev, over_view);
        box_overlay(e);
    } else {
        if (!object_input(e, tool_ev, over_view)) {
            tool_input(e, tool_ev, over_view);
            tool_overlay(e);
        }
        object_overlay(e);
        pose_overlay(e);
        last_op_panel(e);
    }

    m_ui.end_frame();
    m_in_frame = false;
    m_frame_ev = nullptr;
}

void Editor::viewport_hover(VfEngine& e, const platform::WindowEvents& ev) {
    render::Vec3 origin, dir;
    viewport_ray(e, ev.mouse_x - static_cast<f32>(e.view.rect_x),
                 ev.mouse_y - static_cast<f32>(e.view.rect_y), e.view.rect_w, e.view.rect_h, &origin, &dir);
    const model::Document* d = e.models.active();
    m_hover = viewport_pick(e, origin, dir, 0, d && !m_object_mode ? d->active_part : 0);
}

void Editor::dockspace(VfEngine& /*e*/, bool hidden) {
    m_dock_id = ImGui::GetID("vf_main_dock_v8"); // v8: the Timeline (E4.2) joined the default layout
    if (m_reset_layout || !ImGui::DockBuilderGetNode(m_dock_id)) {
        build_default_layout(m_dock_id);
        m_reset_layout = false;
    }
    ImGui::DockSpaceOverViewport(m_dock_id, ImGui::GetMainViewport(),
                                 ImGuiDockNodeFlags_PassthruCentralNode |
                                     (hidden ? ImGuiDockNodeFlags_KeepAliveOnly : ImGuiDockNodeFlags_None));
}

void Editor::build_default_layout(u32 id) {
    // Blender-like: panels around the viewport.
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id, static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_DockSpace) |
                                      ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::DockBuilderSetNodePos(id, vp->WorkPos);
    ImGui::DockBuilderSetNodeSize(id, vp->WorkSize);
    ImGuiID center = id;
    // Below: the Timeline (Pose mode only). Left: tools over the palette. Right: outliner over properties and
    // history (tabs).
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.3f, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.22f, nullptr, &center);
    ImGuiID right_bottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.6f, nullptr, &right);
    ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.19f, nullptr, &center);
    ImGuiID left_bottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.42f, nullptr, &left);
    ImGui::DockBuilderDockWindow("###timeline", bottom);
    ImGui::DockBuilderDockWindow("###outliner", right);
    ImGui::DockBuilderDockWindow("###properties", right_bottom);
    ImGui::DockBuilderDockWindow("###history", right_bottom);
    ImGui::DockBuilderDockWindow("###tools", left);
    ImGui::DockBuilderDockWindow("###palette", left_bottom);
    ImGui::DockBuilderFinish(id);
    m_focus_properties = 2; // the tab is selected once the windows are docked (next frame)
}

// ---- menus ----

void Editor::main_menu(VfEngine& e) {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    model::Document* d = e.models.active();
    if (ImGui::BeginMenu(tr("File"))) {
        if (ImGui::MenuItem(tr("New"), key_hint(Action::FileNew))) {
            new_model(e);
        }
        tip(nullptr, Action::FileNew);
        if (ImGui::MenuItem(tr("Open..."), key_hint(Action::FileOpen))) {
            open_dialog(false);
        }
        tip(nullptr, Action::FileOpen);
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Save"), key_hint(Action::FileSave), false, d != nullptr)) {
            save(e, d->id, false);
        }
        tip(nullptr, Action::FileSave);
        if (ImGui::MenuItem(tr("Save As..."), key_hint(Action::FileSaveAs), false, d != nullptr)) {
            save(e, d->id, true);
        }
        tip(nullptr, Action::FileSaveAs);
        if (ImGui::MenuItem(tr("Save New Version"), key_hint(Action::FileSaveIncremental), false,
                            d != nullptr)) {
            save(e, d->id, false, true);
        }
        tip(tr("Saves the next version next to the file: robot_001, robot_002, ..."),
            Action::FileSaveIncremental, "model.save");
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Import..."))) {
            open_dialog(true);
        }
        tip(tr("MagicaVoxel models, or meshes turned into voxels"), Action::None, "model.import");
        if (ImGui::MenuItem(tr("Picture to voxels..."), nullptr, false, d != nullptr)) {
            platform::window_file_dialog(m_window, kDialogImage, false, kImageFilters, 1, nullptr);
        }
        tip(tr("Every pixel becomes a voxel of the active part"), Action::None, "model.image");
        if (ImGui::MenuItem(tr("Reference Picture..."), nullptr, false, d != nullptr)) {
            platform::window_file_dialog(m_window, kDialogReference, false, kImageFilters, 1, nullptr);
        }
        tip(tr("A drawing or a photo behind the model, facing the current view"), Action::None,
            "model.reference.add");
        if (ImGui::MenuItem(tr("Export..."), nullptr, false, d != nullptr)) {
            export_dialog(e);
        }
        tip(nullptr, Action::None, "model.export");
        if (ImGui::MenuItem(tr("Render to File..."), nullptr, false, d != nullptr)) {
            open_command_form(e, "view.render", "path", d->model.name + ".png");
        }
        tip(tr("A picture, a sprite sheet, or a GIF of a clip or of the turning model"), Action::None,
            "view.render");
        if (ImGui::MenuItem(tr("Icons of a Folder..."))) {
            const usize slash = d ? d->path.find_last_of("/\\") : std::string::npos;
            open_command_form(e, "model.icons", "folder",
                              slash == std::string::npos ? std::string() : d->path.substr(0, slash));
        }
        tip(tr("A picture of every model file in it"), Action::None, "model.icons");
        if (ImGui::MenuItem(tr("Check Model"), nullptr, false, d != nullptr)) {
            check_model(e);
        }
        tip(tr("Finds parts whose colours flicker through each other"), Action::None, "model.check");
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Close"), key_hint(Action::FileClose), false, d != nullptr)) {
            close_model(e, d->id);
        }
        tip(nullptr, Action::FileClose);
        if (ImGui::MenuItem(tr("Quit"), key_hint(Action::Quit))) {
            request_quit(e);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Edit"))) {
        const bool stand = stand_active(e);
        const bool can_undo = e.stages.shown    ? !e.stages.undo.empty()
                              : e.board.shown   ? !e.board.undo.empty()
                              : e.wiki.shown    ? !e.wiki.undo.empty()
                              : e.plan.shown    ? !e.plan.undo.empty()
                              : stand           ? !e.blocks.undo.empty()
                              : boxes_active(e) ? !e.boxes.undo.empty()
                                                : d && d->history.position() > 0;
        const bool can_redo = e.stages.shown    ? !e.stages.redo.empty()
                              : e.board.shown   ? !e.board.redo.empty()
                              : e.wiki.shown    ? !e.wiki.redo.empty()
                              : e.plan.shown    ? !e.plan.redo.empty()
                              : stand           ? !e.blocks.redo.empty()
                              : boxes_active(e) ? !e.boxes.redo.empty()
                                                : d && d->history.position() < d->history.steps().size();
        if (ImGui::MenuItem(tr("Undo"), key_hint(Action::Undo), false, can_undo)) {
            undo(e, false);
        }
        tip(nullptr, Action::Undo);
        if (ImGui::MenuItem(tr("Redo"), key_hint(Action::Redo), false, can_redo)) {
            undo(e, true);
        }
        tip(nullptr, Action::Redo);
        const std::string repeat =
            m_repeat.kind == RepeatOp::Command
                ? std::format("{}: {}", tr("Repeat Last"), m_repeat.name)
                : std::string(m_repeat.kind == RepeatOp::None ? tr("Repeat Last") : tr("Repeat Last: move"));
        if (ImGui::MenuItem(repeat.c_str(), key_hint(Action::RepeatLast), false,
                            m_repeat.kind != RepeatOp::None)) {
            repeat_last(e, *m_frame_ev);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Search Commands..."), key_hint(Action::CommandSearch))) {
            m_open_search = true;
        }
        tip(tr("Find any action of the editor or command of the engine and run it"), Action::CommandSearch);
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Settings..."))) {
            m_show_settings = true;
        }
        ImGui::EndMenu();
    }
    blocks_menu(e);
    if (ImGui::BeginMenu(tr("View"))) {
        render::OrbitCamera& cam = e.view.camera;
        if (ImGui::MenuItem(tr("Front"), "Numpad1")) {
            cam.set_view(render::OrbitCamera::View::Front, false);
        }
        if (ImGui::MenuItem(tr("Back"), "Ctrl+Numpad1")) {
            cam.set_view(render::OrbitCamera::View::Front, true);
        }
        if (ImGui::MenuItem(tr("Right"), "Numpad3")) {
            cam.set_view(render::OrbitCamera::View::Right, false);
        }
        if (ImGui::MenuItem(tr("Left"), "Ctrl+Numpad3")) {
            cam.set_view(render::OrbitCamera::View::Right, true);
        }
        if (ImGui::MenuItem(tr("Top"), "Numpad7")) {
            cam.set_view(render::OrbitCamera::View::Top, false);
        }
        if (ImGui::MenuItem(tr("Bottom"), "Ctrl+Numpad7")) {
            cam.set_view(render::OrbitCamera::View::Top, true);
        }
        if (ImGui::MenuItem(tr("Orthographic"), "Numpad5", cam.ortho)) {
            cam.ortho = !cam.ortho;
        }
        if (ImGui::MenuItem(tr("Frame Model"), "Home")) {
            viewport_frame_model(e);
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(tr("Shading"))) {
            constexpr const char* kNames[4] = {"Solid", "Studio", "Sun", "As in Game"};
            constexpr const char* kIds[4] = {"solid", "studio", "sun", "game"};
            for (usize i = 0; i < 4; ++i) {
                if (ImGui::MenuItem(tr(kNames[i]), nullptr, static_cast<usize>(e.view.light.shading) == i)) {
                    run(e, "view.options", std::format("{{\"shading\":\"{}\"}}", kIds[i]));
                }
            }
            ImGui::Separator();
            const bool lit = e.view.light.shading == render::Shading::Studio ||
                             e.view.light.shading == render::Shading::Sun;
            ImGui::MenuItem(tr("Shadows"), nullptr, &e.view.light.shadows, lit);
            ImGui::MenuItem(tr("Glow"), nullptr, &e.view.light.glow, lit);
            if (e.view.light.shading == render::Shading::Sun ||
                e.view.light.shading == render::Shading::Game) {
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
                ImGui::SliderAngle(tr("Sun Direction"), &e.view.light.sun_yaw, -180, 180);
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
                ImGui::SliderAngle(tr("Sun Height"), &e.view.light.sun_pitch, 5, 90);
            }
            ImGui::EndMenu();
        }
        tip(tr("Studio and Sun show materials: metal, glass, glow"), Action::CycleShading, "view.options");
        bool xray = e.view.xray;
        if (ImGui::MenuItem(tr("X-Ray"), key_hint(Action::ToggleXRay), &xray)) {
            run(e, "view.options", std::format("{{\"xray\":{}}}", xray ? "true" : "false"));
        }
        tip(nullptr, Action::ToggleXRay);
        if (ImGui::MenuItem(tr("Local View"), key_hint(Action::LocalView), !e.view.local.empty())) {
            local_view(e);
        }
        tip(tr("Show only the selected parts"), Action::LocalView);
        if (ImGui::MenuItem(tr("Pose Mode"), key_hint(Action::TogglePose), m_pose_mode)) {
            set_pose_mode(e, !m_pose_mode);
        }
        tip(tr("Bones, poses and animation"), Action::TogglePose);
        ImGui::MenuItem(tr("Grid"), nullptr, &e.view.grid);
        ImGui::MenuItem(tr("Ambient Occlusion"), nullptr, &e.view.ao);
        ImGui::MenuItem(tr("Selection Highlight"), nullptr, &e.view.selection);
        if (ImGui::MenuItem(tr("Clip Off"), nullptr, false, e.view.clip)) {
            e.view.clip = false;
        }
        ImGui::Separator();
        ImGui::MenuItem(tr("Tools"), nullptr, &m_show_tools);
        ImGui::MenuItem(tr("Outliner"), nullptr, &m_show_outliner);
        ImGui::MenuItem(tr("Properties"), nullptr, &m_show_properties);
        ImGui::MenuItem(tr("Palette"), nullptr, &m_show_palette);
        ImGui::MenuItem(tr("History"), nullptr, &m_show_history);
        ImGui::MenuItem(tr("Library"), nullptr, &m_show_library);
        ImGui::MenuItem(tr("Sounds"), nullptr, &m_show_sounds);
        if (ImGui::MenuItem(tr("Project Plan"), key_hint(Action::TogglePlan), e.plan.shown)) {
            toggle_plan(e);
        }
        tip(tr("What to make and in which order: cards, tasks, arrows"), Action::TogglePlan, "plan.show");
        if (ImGui::MenuItem(tr("Content Board"), key_hint(Action::ToggleBoard), e.board.shown)) {
            toggle_board(e);
        }
        tip(tr("Rows of the content on a map: quests in chapters, what opens what"), Action::ToggleBoard,
            "board.show");
        if (ImGui::MenuItem(tr("Stages of the Game"), key_hint(Action::ToggleStages), e.stages.shown)) {
            toggle_stages(e);
        }
        tip(tr("What the player can get on which stage, and what is missing there"), Action::ToggleStages,
            "stages.show");
        if (ImGui::MenuItem(tr("Encyclopedia"), key_hint(Action::ToggleWiki), e.wiki.shown)) {
            toggle_wiki(e);
        }
        tip(tr("Everything there is in the game or will be: monsters, items, mechanics"), Action::ToggleWiki,
            "wiki.show");
        ImGui::MenuItem(tr("Timeline (Pose Mode)"), nullptr, &m_show_timeline);
        if (ImGui::MenuItem(tr("Reset Layout"))) {
            m_reset_layout = true;
            m_show_tools = m_show_outliner = m_show_properties = m_show_palette = m_show_history =
                m_show_timeline = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Help"))) {
        if (ImGui::MenuItem(tr("About VoxForge"))) {
            m_show_about = true;
        }
        ImGui::MenuItem(tr("Dear ImGui Demo"), nullptr, &m_show_demo);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void Editor::check_model(VfEngine& e) {
    const model::Document* d = e.models.active();
    std::string result;
    if (!d || !run(e, "model.check", std::format("{{\"model\":{}}}", d->id), &result)) {
        return;
    }
    yyjson_doc* doc = yyjson_read(result.data(), result.size(), 0);
    yyjson_val* list = yyjson_obj_get(yyjson_doc_get_root(doc), "overlaps");
    std::string text;
    usize i, n;
    yyjson_val* o;
    yyjson_arr_foreach(list, i, n, o) {
        yyjson_val* parts = yyjson_obj_get(o, "parts");
        text += std::format("{}{} + {}", text.empty() ? "" : ", ", yyjson_get_str(yyjson_arr_get(parts, 0)),
                            yyjson_get_str(yyjson_arr_get(parts, 1)));
    }
    yyjson_doc_free(doc);
    if (text.empty()) {
        notify(tr("No mistakes found"), false);
    } else {
        notify(std::format("{}: {}", tr("Parts share visible voxels and will flicker"), text), true);
    }
}

void Editor::status_bar(VfEngine& e) {
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    if (!ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(), ImGuiDir_Down,
                                     ImGui::GetFrameHeight(), flags)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginMenuBar()) {
        const model::Document* d = page_shown(e) ? nullptr : e.models.active();
        if (m_hover.hit && d && !boxes_active(e)) {
            ImGui::Text("%d, %d, %d", m_hover.voxel.x, m_hover.voxel.y, m_hover.voxel.z);
            if (m_hover.value < d->model.palette.size()) {
                const model::PaletteEntry& c = d->model.palette[m_hover.value];
                ImGui::SameLine();
                ImGui::ColorButton("##hover", ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1.0f),
                                   ImGuiColorEditFlags_NoTooltip,
                                   ImVec2(ImGui::GetFontSize(), ImGui::GetFontSize()));
                ImGui::SameLine();
                ImGui::TextUnformatted(c.name.empty() ? model::format_hex_color(c).c_str() : c.name.c_str());
            }
            if (m_hover.part) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s %s", tr("part"), m_hover.part->name.c_str());
            }
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
        }
        if (e.stages.shown) {
            ImGui::TextDisabled("%s", tr("Click: open an entry or a quest  Ctrl+Z: undo"));
        } else if (e.board.shown) {
            ImGui::TextDisabled("%s", tr("LMB: choose, move  Dot at a card: arrow  Double click: new card  "
                                         "RMB, MMB: pan  Wheel: zoom"));
        } else if (e.wiki.shown) {
            ImGui::TextDisabled("%s", tr("Click: open an entry  Ctrl+F: search  N: new entry  "
                                         "Ctrl+Z: undo"));
        } else if (e.plan.shown) {
            ImGui::TextDisabled("%s",
                                tr("LMB: choose, move  Dot above a card: arrow  Double click: new card  "
                                   "RMB, MMB: pan  Wheel: zoom"));
        } else {
            ImGui::TextDisabled("%s  |  %s", tool_hint(e).c_str(),
                                tr("MMB: orbit  Shift+MMB: pan  Wheel: zoom  Numpad 1/3/7: views"));
        }
        if (d) {
            const std::string right =
                boxes_active(e) ? std::format("{}: {}  {}: {}", tr("Boxes"), e.boxes.model.elements.size(),
                                              tr("Textures"), e.boxes.model.textures.size())
                                : std::format("{}: {}  {}: {}", tr("Voxels"), d->model.voxel_count(),
                                              tr("Parts"), d->model.parts.size());
            ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(right.c_str()).x - 16);
            ImGui::TextUnformatted(right.c_str());
        }
        ImGui::EndMenuBar();
    }
    ImGui::End();
}

// ---- file actions ----

void Editor::new_model(VfEngine& e) {
    run(e, "model.new", "{}");
}

void Editor::open_dialog(bool import_vox) {
    if (import_vox) {
        platform::window_file_dialog(m_window, kDialogImport, false, kImportFilters, 1, nullptr);
    } else {
        platform::window_file_dialog(m_window, kDialogOpen, false, kOpenFilters, 1, nullptr);
    }
}

void Editor::save(VfEngine& e, u32 doc, bool save_as, bool incremental) {
    model::Document* d = e.models.find(doc);
    if (!d) {
        return;
    }
    if (save_as || d->path.empty()) { // a first version has no number: Save As names it
        m_dialog_doc = doc;
        const std::string name = d->path.empty() ? model_path(d->model.name) : d->path;
        platform::window_file_dialog(m_window, kDialogSaveAs, true, kModelFilters, 1, name.c_str());
        return;
    }
    const std::string params = incremental ? std::format("{{\"model\":{},\"incremental\":true}}", doc)
                                           : std::format("{{\"model\":{}}}", doc);
    if (run(e, "model.save", params)) {
        notify(std::format("{} {}", tr("Saved"), d->path), false);
    }
}

void Editor::export_dialog(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    m_dialog_doc = d->id;
    const std::string name = d->model.name + ".glb";
    platform::window_file_dialog(m_window, kDialogExport, true, kExportFilters, 4, name.c_str());
}

void Editor::dialog_results(VfEngine& e) {
    u32 tag = 0;
    std::string path;
    if (!platform::window_file_dialog_result(m_window, &tag, &path)) {
        return;
    }
    if (path.empty()) {
        m_close_after_save = false;
        if (m_pending == Pending::Quit) {
            m_pending = Pending::None; // a cancelled Save As cancels the quit as well
        }
        return;
    }
    switch (tag) {
    case kDialogOpenWiki:
    case kDialogNewWiki:
        wiki_file(e, path, tag == kDialogNewWiki);
        break;
    case kDialogOpenStages:
        stages_file(e, path);
        break;
    case kDialogOpenBoard:
        board_file(e, path);
        break;
    case kDialogOpenPlan:
    case kDialogNewPlan:
        plan_file(e, path, tag == kDialogNewPlan);
        break;
    case kDialogOpen:
        if (ends_with(path, plan::kPlanExt)) {
            plan_file(e, path, false);
            break;
        }
        if (ends_with(path, stages::kStagesExt)) {
            stages_file(e, path);
            break;
        }
        if (ends_with(path, board::kBoardExt)) {
            board_file(e, path);
            break;
        }
        if (ends_with(path, wiki::kWikiExt)) {
            wiki_file(e, path, false);
            break;
        }
        e.plan.shown = e.wiki.shown = e.board.shown = e.stages.shown = false;
        run(e,
            ends_with(path, blocks::kFamilyExt)  ? "family.open"
            : ends_with(path, blocks::kBenchExt) ? "bench.open"
            : ends_with(path, ".vox")            ? "model.import"
            : ends_with(path, ".vfmodel.toml")   ? "model.open"
            : ends_with(path, ".toml") || ends_with(path, ".bbmodel") || ends_with(path, ".json")
                ? "box.open"
                : "model.open",
            std::format("{{\"path\":{}}}", jstr(path)));
        break;
    case kDialogSaveFamily:
    case kDialogSaveStand: {
        const std::string_view ext = tag == kDialogSaveFamily ? blocks::kFamilyExt : blocks::kBenchExt;
        if (!ends_with(path, ext)) {
            path =
                path.substr(0, ends_with(path, ".toml") ? path.size() - 5 : path.size()) + std::string(ext);
        }
        if (tag == kDialogSaveFamily
                ? run(e, "family.save",
                      std::format("{{\"family\":{},\"path\":{}}}", jstr(m_dialog_family), jstr(path)))
                : run(e, "bench.save", std::format("{{\"path\":{}}}", jstr(path)))) {
            notify(std::format("{} {}", tr("Saved"), path), false);
        }
        break;
    }
    case kDialogSaveBox:
        if (!ends_with(path, ".toml")) {
            path += ".toml";
        }
        if (run(e, "box.save", std::format("{{\"path\":{}}}", jstr(path)))) {
            notify(std::format("{} {}", tr("Saved"), path), false);
        }
        break;
    case kDialogLibrary:
        std::replace(path.begin(), path.end(), '\\', '/');
        m_library.folder = path.substr(0, path.find_last_of('/'));
        m_library.scanned = false;
        ImGui::MarkIniSettingsDirty();
        break;
    case kDialogStandModel:
        m_stand_model = path;
        m_stand_tool = 0;
        break;
    case kDialogImport:
        if (model::is_mesh_path(path)) { // the size in voxels is the person's choice
            open_command_form(e, "model.import", "path", path);
        } else {
            run(e, "model.import", std::format("{{\"path\":{}}}", jstr(path)));
        }
        break;
    case kDialogImage:
        open_command_form(e, "model.image", "path", path);
        break;
    case kDialogReference: {
        const model::Document* d = e.models.active();
        if (!d) {
            break;
        }
        // Behind the model as it is seen now, as large as the model.
        const render::Vec3 f = e.view.camera.forward();
        const f32 v[3] = {f.x, f.y, f.z};
        const i32 axis = std::abs(v[0]) > std::abs(v[1]) && std::abs(v[0]) > std::abs(v[2]) ? 0
                         : std::abs(v[1]) > std::abs(v[2])                                  ? 1
                                                                                            : 2;
        const IBox b = d->model.bounds().empty() ? IBox{{-8, 0, -8}, {7, 15, 7}} : d->model.bounds();
        const f32 lo[3] = {static_cast<f32>(b.min.x), static_cast<f32>(b.min.y), static_cast<f32>(b.min.z)};
        const f32 hi[3] = {static_cast<f32>(b.max.x + 1), static_cast<f32>(b.max.y + 1),
                           static_cast<f32>(b.max.z + 1)};
        f32 c[3], width = 0;
        for (i32 i = 0; i < 3; ++i) {
            c[i] = i != axis ? (lo[i] + hi[i]) * 0.5f : v[i] > 0 ? hi[i] + 1 : lo[i] - 1;
            width = i != axis ? std::max(width, hi[i] - lo[i]) : width;
        }
        run(e, "model.reference.add",
            std::format(
                "{{\"model\":{},\"path\":{},\"axis\":\"{}\",\"center\":[{},{},{}],\"width\":{},\"flip\":{}}}",
                d->id, jstr(path), static_cast<char>('x' + axis), c[0], c[1], c[2], width,
                axis != 1 && v[axis] > 0 ? "true" : "false"));
        break;
    }
    case kDialogSaveAs: {
        path = model_path(std::move(path));
        if (run(e, "model.save", std::format("{{\"model\":{},\"path\":{}}}", m_dialog_doc, jstr(path)))) {
            notify(std::format("{} {}", tr("Saved"), path), false);
            if (m_close_after_save) {
                run(e, "model.close", std::format("{{\"model\":{}}}", m_dialog_doc));
            }
        }
        m_close_after_save = false;
        break;
    }
    case kDialogExport:
        if (!ends_with(path, ".vox") && !model::is_mesh_path(path)) {
            path += ".glb";
        }
        if (run(e, "model.export", std::format("{{\"model\":{},\"path\":{}}}", m_dialog_doc, jstr(path)))) {
            notify(std::format("{} {}", tr("Exported"), path), false);
        }
        break;
    default:
        break;
    }
}

void Editor::close_model(VfEngine& e, u32 doc) {
    const model::Document* d = e.models.find(doc);
    if (!d) {
        return;
    }
    if (d->dirty) {
        m_pending = Pending::Close;
        m_pending_doc = doc;
        m_open_unsaved = true;
        return;
    }
    run(e, "model.close", std::format("{{\"model\":{}}}", doc));
}

void Editor::request_quit(VfEngine& e) {
    for (const auto& d : e.models.documents()) {
        if (d->dirty) {
            m_pending = Pending::Quit;
            m_open_unsaved = true;
            return;
        }
    }
    if (!unsaved_blocks(e).empty()) {
        m_pending = Pending::Quit;
        m_open_unsaved = true;
        return;
    }
    m_quit = true;
}

void Editor::undo(VfEngine& e, bool redo, u64 steps) {
    if (e.stages.shown) {
        if (!(redo ? e.stages.redo : e.stages.undo).empty()) {
            run(e, redo ? "stages.redo" : "stages.undo", "{}");
        }
        return;
    }
    if (e.board.shown) {
        if (!(redo ? e.board.redo : e.board.undo).empty()) {
            run(e, redo ? "board.redo" : "board.undo", "{}");
        }
        return;
    }
    if (e.wiki.shown) {
        if (!(redo ? e.wiki.redo : e.wiki.undo).empty()) {
            run(e, redo ? "wiki.redo" : "wiki.undo", "{}");
        }
        return;
    }
    if (e.plan.shown) {
        if (!(redo ? e.plan.redo : e.plan.undo).empty()) {
            run(e, redo ? "plan.redo" : "plan.undo", "{}");
        }
        return;
    }
    const model::Document* d = e.models.active();
    if (!d || steps == 0) {
        return;
    }
    if (stand_active(e)) {
        if (!(redo ? e.blocks.redo : e.blocks.undo).empty()) {
            run(e, redo ? "bench.redo" : "bench.undo", "{}");
        }
        return;
    }
    if (boxes_active(e)) {
        if (!(redo ? e.boxes.redo : e.boxes.undo).empty()) {
            run(e, redo ? "box.redo" : "box.undo", "{}");
        }
        return;
    }
    const bool possible =
        redo ? d->history.position() < d->history.steps().size() : d->history.position() > 0;
    if (possible) {
        run(e, redo ? "model.redo" : "model.undo",
            std::format("{{\"model\":{},\"steps\":{}}}", d->id, steps));
    }
}

void Editor::unsaved_modal(VfEngine& e) {
    const char* title = tr("Unsaved Changes");
    const std::string id = std::string(title) + "###unsaved";
    if (m_open_unsaved) {
        ImGui::OpenPopup(id.c_str());
        m_open_unsaved = false;
    }
    if (!ImGui::BeginPopupModal(id.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    bool close = false;
    if (m_pending == Pending::Close) {
        const model::Document* d = e.models.find(m_pending_doc);
        if (!d) {
            close = true;
        } else {
            ImGui::Text(tr("Model '%s' has unsaved changes."), d->model.name.c_str());
            ImGui::Spacing();
            if (ImGui::Button(d->path.empty() ? tr("Save As...") : tr("Save"))) {
                if (d->path.empty()) {
                    m_close_after_save = true;
                    save(e, d->id, true);
                } else if (run(e, "model.save", std::format("{{\"model\":{}}}", d->id))) {
                    run(e, "model.close", std::format("{{\"model\":{}}}", d->id));
                }
                close = true;
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Don't Save"))) {
                run(e, "model.close", std::format("{{\"model\":{}}}", d->id));
                close = true;
            }
        }
    } else if (m_pending == Pending::Quit) {
        ImGui::TextUnformatted(tr("Not saved yet:"));
        const std::vector<UnsavedBlocks> blocks = unsaved_blocks(e);
        bool all_have_paths = true;
        for (const auto& d : e.models.documents()) {
            if (d->dirty) {
                ImGui::BulletText("%s%s", d->model.name.c_str(), d->path.empty() ? tr(" (never saved)") : "");
                all_have_paths &= !d->path.empty();
            }
        }
        for (const UnsavedBlocks& b : blocks) {
            ImGui::BulletText("%s%s", b.name.c_str(), b.has_path ? "" : tr(" (never saved)"));
            all_have_paths &= b.has_path;
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(!all_have_paths);
        if (ImGui::Button(tr("Save All and Quit"))) {
            bool ok = true;
            for (const auto& d : e.models.documents()) {
                if (d->dirty) {
                    ok &= run(e, "model.save", std::format("{{\"model\":{}}}", d->id));
                }
            }
            for (const UnsavedBlocks& b : blocks) {
                ok = ok && run(e, b.command, b.params);
            }
            m_quit = ok;
            close = true;
        }
        ImGui::EndDisabled();
        if (!all_have_paths && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", tr("Give the new files a name first (File and Blocks menus)"));
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Quit Without Saving"))) {
            m_quit = true;
            close = true;
        }
    } else {
        close = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        close = true;
    }
    if (close) {
        m_pending = Pending::None;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---- small windows ----

void Editor::settings_window(VfEngine& e) {
    ImGui::SetNextWindowSize(ImVec2(560 * m_ui.scale(), 520 * m_ui.scale()), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(m_title_settings.c_str(), &m_show_settings, ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    if (!m_show_settings) {
        m_capture_action = Action::None; // closed while waiting for a key
    }
    if (!ImGui::BeginTabBar("##settings_tabs")) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabItem(tr("Interface"))) {
        interface_settings();
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem(tr("Keys"))) {
        keys_settings(e);
        ImGui::EndTabItem();
    } else {
        m_capture_action = Action::None;
    }
    if (ImGui::BeginTabItem(tr("Files"))) {
        files_settings(e);
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    ImGui::End();
}

void Editor::interface_settings() {
    const char* languages[] = {"Русский", "English"};
    int lang = m_ui.i18n().language() == ui::Language::Russian ? 0 : 1;
    if (ImGui::Combo(tr("Language"), &lang, languages, 2)) {
        m_language_setting = lang == 0 ? "ru" : "en";
        apply_language();
        ImGui::MarkIniSettingsDirty();
    }
    int percent = static_cast<int>(m_ui.scale() * 100.0f + 0.5f);
    if (ImGui::SliderInt(tr("Interface Scale"), &percent, 75, 250, "%d%%")) {
        percent = (percent + 12) / 25 * 25; // steps of 25%
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        m_ui.set_scale(static_cast<f32>(percent) / 100.0f);
        ImGui::MarkIniSettingsDirty();
    }
    const char* themes[] = {tr("Dark"), tr("Light"), tr("High Contrast")};
    int theme = static_cast<int>(m_ui.theme());
    if (ImGui::Combo(tr("Theme"), &theme, themes, 3)) {
        m_ui.set_theme(static_cast<ui::Theme>(theme));
        m_theme_setting = ui::theme_code(m_ui.theme());
        ImGui::MarkIniSettingsDirty();
    }
    if (ImGui::Checkbox(tr("Command names in tooltips"), &m_cmd_tooltips)) {
        ImGui::MarkIniSettingsDirty();
    }
    tip(tr("Tooltips show the engine command a button runs: an agent can do the same through RPC"));
    if (ImGui::Button(tr("Reset Layout"))) {
        m_reset_layout = true;
    }
    ImGui::TextDisabled("%s", ImGui::GetIO().IniFilename);
}

void Editor::files_settings(VfEngine& e) {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    if (ImGui::SliderInt(tr("Autosave every"), &m_autosave_min, 0, 30, tr("%d min"))) {
        ImGui::MarkIniSettingsDirty();
    }
    tip(tr("Copies of changed models go to the autosave folder; after a crash the editor offers to recover "
           "them. 0 turns autosave off"));
    if (ImGui::Button(tr("Save Copies Now"))) {
        m_autosave.save_now(e.models);
    }
    ImGui::TextDisabled("%s %s", tr("Copies are kept in"), m_autosave.dir().c_str());
    ImGui::TextDisabled("%s: %llu", tr("Copies written"),
                        static_cast<unsigned long long>(m_autosave.copies_written()));
    if (!m_autosave.last_error().empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", m_autosave.last_error().c_str());
    }
}

// Copies left by a crash: recover each one (model.recover: a new unsaved model that refers to the
// original file) or discard it; "Later" keeps them for the next start.
void Editor::recovery_window(VfEngine& e) {
    if (m_open_recovery) {
        ImGui::OpenPopup("###recovery");
        m_open_recovery = false;
    }
    const std::string title = std::string(tr("Recover Models")) + "###recovery";
    ImGui::SetNextWindowSize(ImVec2(620 * m_ui.scale(), 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    ImGui::TextWrapped(
        "%s", tr("The editor did not close properly last time. Copies of unsaved models were found:"));
    ImGui::Separator();
    auto recover = [&](const RecoveryItem& item) {
        JsonWriter w;
        w.begin_object();
        w.key("file");
        w.string(item.file);
        w.key("path");
        w.string(item.path);
        w.end_object();
        if (!run(e, "model.recover", w.str())) {
            return false;
        }
        m_autosave.save_now(e.models); // the new session's copy exists before the old one goes
        m_autosave.discard(item);
        notify(std::format("{} {}", tr("Recovered"), item.name), false);
        return true;
    };
    i32 remove = -1;
    for (usize i = 0; i < m_recovery.size(); ++i) {
        const RecoveryItem& item = m_recovery[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextUnformatted(item.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s  %s", item.time.c_str(),
                            item.path.empty() ? tr("(never saved)") : item.path.c_str());
        if (ImGui::Button(tr("Recover")) && recover(item)) {
            remove = static_cast<i32>(i);
        }
        tip(nullptr, Action::None, "model.recover");
        ImGui::SameLine();
        if (ImGui::Button(tr("Discard"))) {
            m_autosave.discard(item);
            remove = static_cast<i32>(i);
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        m_recovery.erase(m_recovery.begin() + remove);
    }
    ImGui::Separator();
    bool close = m_recovery.empty();
    if (ImGui::Button(tr("Recover All"))) {
        std::erase_if(m_recovery, recover);
        close = m_recovery.empty();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Discard All"))) {
        for (const RecoveryItem& item : m_recovery) {
            m_autosave.discard(item);
        }
        m_recovery.clear();
        close = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Later"))) {
        close = true; // the copies stay for the next start
    }
    if (close) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void Editor::about_window() {
    if (!ImGui::Begin(m_title_about.c_str(), &m_show_about,
                      ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted("VoxForge Studio");
    ImGui::TextDisabled("%s", tr("Voxel model editor of the VoxForge engine"));
    ImGui::Separator();
    ImGui::TextUnformatted(tr("Third-party software:"));
    ImGui::BulletText("Dear ImGui %s (MIT)", IMGUI_VERSION);
    ImGui::BulletText("SDL 3 (zlib), Vulkan-Headers, volk, VMA, vk-bootstrap (MIT / Apache-2.0)");
    ImGui::BulletText("flecs, yyjson, toml++, zstd, stb (MIT / BSD / public domain)");
    ImGui::BulletText("RmlUi (MIT), FreeType (FreeType License)");
    ImGui::BulletText("Noto Sans (SIL Open Font License 1.1)");
    ImGui::End();
}

void Editor::notifications() {
    const u64 now = platform::now_ns();
    std::erase_if(m_notes, [now](const Notification& n) { return n.until_ns <= now; });
    if (m_notes.empty()) {
        return;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 pad = 12.0f * m_ui.scale();
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x - pad, vp->WorkPos.y + vp->WorkSize.y - pad), ImGuiCond_Always,
        ImVec2(1, 1));
    ImGui::SetNextWindowBgAlpha(0.9f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##notifications", nullptr, flags)) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        for (const Notification& n : m_notes) {
            if (n.error) {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", n.text.c_str());
            } else {
                ImGui::TextUnformatted(n.text.c_str());
            }
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

} // namespace vf::editor
