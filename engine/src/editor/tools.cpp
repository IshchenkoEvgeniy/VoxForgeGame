// Viewport tools of the model editor (phase 3 E2.2; chapter 11, "Функции"): pencil, eraser, paint,
// fill, eyedropper, selections, Shift+A primitives with the "last operation" panel, extrude, copy
// and paste. Every change is a command on the active part (source "user"); a brush stroke is one
// history group, so one Ctrl+Z undoes it.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "model/sculpt.h"
#include "model/session.h"
#include "render/math3d.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>

namespace vf::editor {
namespace {

using render::Vec3;

constexpr const char* kShapes[] = {"box", "ellipsoid", "cylinder", "cone", "pyramid", "torus"};
constexpr const char* kShapeLabels[] = {"Box", "Ellipsoid", "Cylinder", "Cone", "Pyramid", "Torus"};
constexpr const char* kAxes[] = {"x", "y", "z"};
constexpr const char* kModes[] = {"add", "remove", "paint"};
constexpr const char* kModeLabels[] = {"Add", "Remove", "Paint"};

struct ToolInfo {
    const char* name; // English, translated with tr()
    const char* hint; // status bar
};
// Indexed by Editor::Tool.
constexpr ToolInfo kTools[] = {
    {"Pencil", "LMB: draw  Ctrl+LMB: pick colour  [ ]: size"},
    {"Eraser", "LMB: erase  [ ]: size"},
    {"Paint", "LMB: recolour  Ctrl+LMB: pick colour  [ ]: size"},
    {"Fill", "LMB: recolour the region  Shift+LMB: fill the empty area in front of the face"},
    {"Eyedropper", "LMB: pick the colour under the cursor"},
    {"Sculpt", "LMB: sculpt  Ctrl: reverse  Shift: smooth  [ ]: size"},
    {"Box select", "Drag: select in a rectangle  Click: face  Shift: add  Ctrl: subtract"},
    {"Lasso select", "Drag: select in a freehand outline  Shift: add  Ctrl: subtract"},
    {"Wand", "Click: connected voxels  Shift: add  Ctrl: subtract"},
    {"Face select", "Click: the flat face under the cursor  Shift: add  Ctrl: subtract  Alt+E: extrude"},
    {"Ruler", "Drag: measure between two points of the model or the floor"},
};
static_assert(std::size(kTools) == 11, "one entry per tool");

std::string vec3(IVec3 v) {
    return std::format("[{},{},{}]", v.x, v.y, v.z);
}

i32& comp(IVec3& v, i32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}
f32 comp(Vec3 v, i32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

i32 normal_axis(IVec3 n) {
    return n.x != 0 ? 0 : n.y != 0 ? 1 : 2;
}

const char* select_mode(bool shift, bool ctrl) {
    return shift && ctrl ? "intersect" : shift ? "add" : ctrl ? "subtract" : "replace";
}

// View pixels (drawable, relative to the view rectangle) -> ImGui screen coordinates.
ImVec2 to_screen(const VfEngine& e, f32 x, f32 y) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    return {vp->Pos.x + (static_cast<f32>(e.view.rect_x) + x) / io.DisplayFramebufferScale.x,
            vp->Pos.y + (static_cast<f32>(e.view.rect_y) + y) / io.DisplayFramebufferScale.y};
}

// Wire box over voxels min..max (inclusive, model coordinates).
void draw_box(const VfEngine& e, const ViewProjector& proj, IVec3 min, IVec3 max, ImU32 color,
              f32 thickness) {
    const f32 lo[3] = {static_cast<f32>(min.x), static_cast<f32>(min.y), static_cast<f32>(min.z)};
    const f32 hi[3] = {static_cast<f32>(max.x + 1), static_cast<f32>(max.y + 1), static_cast<f32>(max.z + 1)};
    ImVec2 c[8];
    for (u32 i = 0; i < 8; ++i) {
        f32 x, y;
        if (!proj.project({(i & 1) ? hi[0] : lo[0], (i & 2) ? hi[1] : lo[1], (i & 4) ? hi[2] : lo[2]}, &x,
                          &y)) {
            return; // a corner behind the camera: skip rather than draw nonsense
        }
        c[i] = to_screen(e, x, y);
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    static constexpr u8 kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                         {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& ed : kEdges) {
        dl->AddLine(c[ed[0]], c[ed[1]], color, thickness);
    }
}

} // namespace

std::string Editor::tool_hint(const VfEngine& e) const {
    if (stand_active(e)) {
        return stand_hint(e);
    }
    if (boxes_active(e)) {
        return box_hint(e);
    }
    if (m_modal != kModalNone) {
        return tr("X/Y/Z: axis  digits: value  Ctrl: fine steps  LMB/Enter: apply  RMB/Esc: cancel");
    }
    if (m_pose_mode) {
        std::string out = tr("Pose: LMB select a bone  Shift+RMB: 3D cursor");
        for (const Action a :
             {Action::Move, Action::Rotate, Action::InsertKey, Action::PlayStop, Action::TogglePose}) {
            const std::string key = m_keymap.hint(a);
            if (!key.empty()) {
                out += std::format("  {} {}", key, tr(action_info(a).label));
            }
        }
        return out;
    }
    if (m_object_mode) {
        // The keys come from the keymap: a remapped key shows up here too.
        std::string out = tr("Object: LMB select  Shift: add");
        for (const Action a : {Action::Move, Action::Rotate, Action::Scale, Action::Duplicate, Action::Join,
                               Action::Hide, Action::ShowAll, Action::DeleteParts, Action::ToggleMode}) {
            const std::string key = m_keymap.hint(a);
            if (!key.empty()) {
                out += std::format("  {} {}", key, tr(action_info(a).label));
            }
        }
        return out;
    }
    return tr(kTools[static_cast<u32>(m_tool)].hint);
}

bool Editor::pick_at(VfEngine& e, f32 x, f32 y, u32 only_part, ViewportHit* hit) const {
    Vec3 o, d;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &d);
    *hit = viewport_pick(e, o, d, only_part, m_object_mode ? 0 : only_part);
    return hit->hit;
}

// Where a brush tool writes under the cursor (model coordinates). The pencil puts voxels on the
// face under the cursor (or on the grid floor) and then stays in that layer for the whole stroke,
// so it does not climb onto the voxels it has just drawn; eraser and paint take the voxel itself.
bool Editor::brush_target(VfEngine& e, f32 x, f32 y, bool start, IVec3* out) {
    const model::Document* d = e.models.active();
    if (!d) {
        return false;
    }
    if (m_tool != Tool::Pencil) {
        ViewportHit h;
        if (!pick_at(e, x, y, d->active_part, &h)) {
            return false;
        }
        *out = h.voxel;
        return true;
    }
    Vec3 o, dir;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &dir);
    if (start) {
        const ViewportHit h = viewport_pick(e, o, dir, 0, d->active_part);
        if (h.hit) {
            *out = h.voxel + h.normal;
            m_stroke_axis = normal_axis(h.normal);
            m_stroke_layer = comp(*out, m_stroke_axis);
            return true;
        }
        m_stroke_axis = 1; // the grid floor: layer y = 0
        m_stroke_layer = 0;
    }
    // Intersect the ray with the middle plane of the stroke layer.
    const f32 dn = comp(dir, m_stroke_axis);
    if (std::abs(dn) < 1e-6f) {
        return false;
    }
    const f32 t = (static_cast<f32>(m_stroke_layer) + 0.5f - comp(o, m_stroke_axis)) / dn;
    if (t <= 0) {
        return false;
    }
    const Vec3 p = o + dir * t;
    *out = {static_cast<i32>(std::floor(p.x)), static_cast<i32>(std::floor(p.y)),
            static_cast<i32>(std::floor(p.z))};
    comp(*out, m_stroke_axis) = m_stroke_layer;
    return true;
}

// One brush segment (or a single dab when from == to), mirrored by the symmetry planes.
void Editor::stroke_to(VfEngine& e, IVec3 to) {
    model::Document* d = e.models.find(m_stroke_doc);
    const model::Part* part = d ? d->model.find_part(m_stroke_part) : nullptr;
    if (!part) {
        finish_stroke(e);
        return;
    }
    const IVec3 from = m_stroke_last;
    const char* mode = m_tool == Tool::Eraser ? "remove" : m_tool == Tool::Paint ? "paint" : "add";
    for (u32 mirror = 0; mirror < 8; ++mirror) {
        bool skip = false;
        IVec3 a = from, b = to;
        for (i32 axis = 0; axis < 3; ++axis) {
            if ((mirror >> axis) & 1u) {
                if (!m_symmetry[axis]) {
                    skip = true;
                    break;
                }
                comp(a, axis) = -1 - comp(a, axis); // the plane between voxels -1 and 0
                comp(b, axis) = -1 - comp(b, axis);
            }
        }
        if (skip) {
            continue;
        }
        a = a - part->offset;
        b = b - part->offset;
        std::string params = std::format(
            "{{\"model\":{},\"part\":{},\"points\":[{},{}],\"radius\":{},\"shape\":\"{}\",\"mode\":\"{}\"",
            d->id, part->id, vec3(a), vec3(b), m_brush_radius, m_brush_sphere ? "sphere" : "cube", mode);
        if (m_tool != Tool::Eraser) {
            params += std::format(",\"color\":{}", m_color);
        }
        params += "}";
        if (!run(e, "model.brush", params)) {
            finish_stroke(e); // a locked part, a bad colour: one message, not one per frame
            return;
        }
    }
    m_stroke_last = to;
}

void Editor::finish_stroke(VfEngine& e) {
    if (!m_stroke) {
        return;
    }
    m_stroke = m_sculpting = false;
    m_sculpt_before.clear();
    if (e.models.find(m_stroke_doc)) {
        run(e, "model.history.end_group", std::format("{{\"model\":{}}}", m_stroke_doc));
    }
}

void Editor::select_click(VfEngine& e, f32 x, f32 y, const char* mode) {
    const model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    const model::Part* part = d->model.find_part(d->active_part);
    ViewportHit h;
    if (!part || !pick_at(e, x, y, d->active_part, &h)) {
        if (std::string_view(mode) == "replace") {
            run(e, "model.select", std::format("{{\"model\":{},\"by\":\"none\"}}", d->id));
        }
        return;
    }
    const IVec3 local = h.voxel - part->offset;
    if (m_tool == Tool::SelectWand) {
        run(e, "model.select",
            std::format(
                "{{\"model\":{},\"part\":{},\"by\":\"wand\",\"start\":{},\"same_color\":{},\"mode\":\"{}\"}}",
                d->id, part->id, vec3(local), m_wand_same_color ? "true" : "false", mode));
    } else {
        if (run(e, "model.select",
                std::format(
                    "{{\"model\":{},\"part\":{},\"by\":\"face\",\"start\":{},\"normal\":{},\"mode\":\"{}\"}}",
                    d->id, part->id, vec3(local), vec3(h.normal), mode))) {
            m_face_normal = h.normal;
        }
    }
}

// ---- panel ----

void Editor::tools_panel(VfEngine& e) {
    ImGuiWindowClass wc;
    wc.DockNodeFlagsOverrideSet = static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_NoWindowMenuButton) |
                                  ImGuiDockNodeFlags_NoCloseButton;
    ImGui::SetNextWindowClass(&wc);
    if (!ImGui::Begin(m_title_tools.c_str(), &m_show_tools)) {
        ImGui::End();
        return;
    }
    const f32 w = ImGui::GetContentRegionAvail().x;
    if (stand_active(e)) {
        stand_tools(e, w);
        ImGui::End();
        return;
    }
    if (boxes_active(e)) {
        box_tools(e);
        ImGui::End();
        return;
    }
    // Mode switch (Tab, Ctrl+Tab), like Blender's Edit / Object / Pose modes.
    const f32 third = (w - ImGui::GetStyle().ItemSpacing.x * 2) / 3.0f;
    static constexpr const char* kModeNames[] = {"Edit Mode", "Object Mode", "Pose Mode"};
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1, ImGui::GetStyle().FramePadding.y));
    const int current = m_pose_mode ? 2 : m_object_mode ? 1 : 0;
    for (int m = 0; m < 3; ++m) {
        if (m > 0) {
            ImGui::SameLine();
        }
        const bool on = m == current;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(tr(kModeNames[m]), ImVec2(third, 0)) && !on) {
            if (m == 2) {
                set_pose_mode(e, true);
            } else {
                set_mode(e, m == 1);
            }
        }
        if (on) {
            ImGui::PopStyleColor();
        }
        tip(m == 2 ? tr("Bones, poses and animation")
                   : tr("Switch between Edit (voxels) and Object (whole parts)"),
            m == 2 ? Action::TogglePose : Action::ToggleMode);
    }
    ImGui::PopStyleVar();
    ImGui::Separator();
    if (m_pose_mode) {
        pose_panel(e);
        ImGui::End();
        return;
    }
    if (m_object_mode) {
        object_panel(e);
        ImGui::Separator();
        bool xray = e.view.xray;
        if (ImGui::Checkbox(tr("X-Ray"), &xray)) {
            run(e, "view.options", std::format("{{\"xray\":{}}}", xray ? "true" : "false"));
        }
        tip(tr("See through the model"), Action::ToggleXRay);
        ImGui::End();
        return;
    }
    for (u32 i = 0; i < static_cast<u32>(Tool::Count); ++i) {
        if (i == static_cast<u32>(Tool::SelectBox)) {
            ImGui::Separator();
        }
        const bool on = static_cast<u32>(m_tool) == i;
        if (ImGui::Selectable(std::format("{}##tool{}", tr(kTools[i].name), i).c_str(), on)) {
            select_tool(e, static_cast<u8>(i));
        }
        const Action action = static_cast<Action>(static_cast<u32>(Action::ToolPencil) + i);
        tip(tr(kTools[i].hint), action);
        // The hotkey at the right edge of the row (from the keymap).
        const std::string key = m_keymap.hint(action);
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        const ImVec2 ks = ImGui::CalcTextSize(key.c_str());
        ImGui::GetWindowDrawList()->AddText(ImVec2(hi.x - ks.x - 4, lo.y + (hi.y - lo.y - ks.y) * 0.5f),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled), key.c_str());
    }
    ImGui::Separator();
    if (m_tool == Tool::Pencil || m_tool == Tool::Eraser || m_tool == Tool::Paint || m_tool == Tool::Sculpt) {
        if (m_tool == Tool::Sculpt) {
            sculpt_panel(w);
        } else {
            ImGui::TextUnformatted(tr("Size"));
            ImGui::SetNextItemWidth(w);
            ImGui::SliderInt("##size", &m_brush_radius, 0, 32);
            int shape = m_brush_sphere ? 1 : 0;
            ImGui::RadioButton(tr("Cube"), &shape, 0);
            ImGui::SameLine();
            ImGui::RadioButton(tr("Sphere"), &shape, 1);
            m_brush_sphere = shape == 1;
        }
        ImGui::TextUnformatted(tr("Symmetry"));
        for (i32 a = 0; a < 3; ++a) {
            if (a > 0) {
                ImGui::SameLine();
            }
            ImGui::Checkbox(std::format("{}##sym", static_cast<char>('X' + a)).c_str(), &m_symmetry[a]);
            tip(tr("Mirror strokes across the plane through the model origin"),
                static_cast<Action>(static_cast<u32>(Action::SymmetryX) + static_cast<u32>(a)));
        }
    } else if (m_tool == Tool::Fill) {
        ImGui::Checkbox(tr("In the clicked layer"), &m_fill_layer);
    } else if (m_tool == Tool::SelectWand) {
        ImGui::Checkbox(tr("Same colour only"), &m_wand_same_color);
    }
    const model::Document* d = e.models.active();
    if (d && d->selection.count() > 0) {
        ImGui::Separator();
        ImGui::Text("%s: %llu", tr("Selected"), static_cast<unsigned long long>(d->selection.count()));
        if (ImGui::Button(tr("Extrude"))) {
            extrude(e);
        }
        tip(tr("Copy the selection one voxel along the face normal"), Action::Extrude);
        ImGui::SameLine();
        if (ImGui::Button(tr("Delete"))) {
            run(e, "model.selection.delete", std::format("{{\"model\":{}}}", d->id));
        }
        tip(nullptr, Action::SelectionDelete);
        ImGui::SameLine();
        if (ImGui::Button(tr("Paint##sel"))) {
            run(e, "model.selection.paint", std::format("{{\"model\":{},\"color\":{}}}", d->id, m_color));
        }
        tip(tr("Recolour the selection with the current colour"), Action::None, "model.selection.paint");
        if (ImGui::Button(tr("Grow"))) {
            run(e, "model.select", std::format("{{\"model\":{},\"by\":\"grow\"}}", d->id));
        }
        tip(nullptr, Action::SelectGrow);
        ImGui::SameLine();
        if (ImGui::Button(tr("Shrink"))) {
            run(e, "model.select", std::format("{{\"model\":{},\"by\":\"shrink\"}}", d->id));
        }
        tip(nullptr, Action::SelectShrink);
        ImGui::SameLine();
        if (ImGui::Button(tr("Invert"))) {
            run(e, "model.select", std::format("{{\"model\":{},\"by\":\"invert\"}}", d->id));
        }
        tip(nullptr, Action::SelectInvert);
        ImGui::SameLine();
        if (ImGui::Button(tr("None"))) {
            run(e, "model.select", std::format("{{\"model\":{},\"by\":\"none\"}}", d->id));
        }
    }
    ImGui::End();
}

// The corner of the voxel grid nearest to what is under the mouse: a surface, or the floor.
bool Editor::ruler_point(const VfEngine& e, f32 x, f32 y, Vec3* out) const {
    Vec3 o, dir, p;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &dir);
    const ViewportHit h = viewport_pick(e, o, dir);
    if (h.hit) {
        p = o + render::normalize(dir) * h.t;
    } else if (std::abs(dir.y) > 1e-6f && -o.y / dir.y > 0) {
        p = o + dir * (-o.y / dir.y);
    } else {
        return false;
    }
    *out = {std::round(p.x), std::round(p.y), std::round(p.z)};
    return true;
}

// ---- mouse ----

void Editor::tool_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    model::Document* d = e.models.active();
    const f32 x = ev.mouse_x - static_cast<f32>(e.view.rect_x);
    const f32 y = ev.mouse_y - static_cast<f32>(e.view.rect_y);

    if (m_ruler_drag) {
        ruler_point(e, x, y, &m_ruler_b);
        m_ruler_drag = ev.left;
        return;
    }
    // Continue or finish what a press started (even outside the view: the drag keeps going).
    if (m_sculpting) {
        sculpt_move(e, ev, x, y);
        return;
    }
    if (m_stroke) {
        if (!ev.left) {
            finish_stroke(e);
        } else {
            IVec3 p;
            if (brush_target(e, x, y, false, &p) && !(p == m_stroke_last)) {
                stroke_to(e, p);
            }
        }
        return;
    }
    if (m_tool_drag) {
        m_drag_x1 = x;
        m_drag_y1 = y;
        if (m_tool == Tool::SelectLasso && ev.left) {
            const usize n = m_lasso.size();
            const f32 dx = x - m_lasso[n - 2], dy = y - m_lasso[n - 1];
            if (dx * dx + dy * dy >= 16.0f && n < 2 * 4096) {
                m_lasso.push_back(x);
                m_lasso.push_back(y);
            }
        }
        if (!ev.left) {
            m_tool_drag = false;
            const char* mode = select_mode(ev.shift, ev.ctrl);
            const f32 dx = m_drag_x1 - m_drag_x0, dy = m_drag_y1 - m_drag_y0;
            const bool click =
                dx * dx + dy * dy < 16.0f || (m_tool == Tool::SelectLasso && m_lasso.size() < 6);
            if (click) {
                select_click(e, m_drag_x0, m_drag_y0, mode);
            } else if (d && m_tool == Tool::SelectBox) {
                run(e, "model.select",
                    std::format("{{\"model\":{},\"by\":\"rect\",\"rect\":[{},{},{},{}],\"mode\":\"{}\"}}",
                                d->id, m_drag_x0, m_drag_y0, m_drag_x1, m_drag_y1, mode));
            } else if (d) {
                std::string pts;
                for (usize i = 0; i + 1 < m_lasso.size(); i += 2) {
                    pts += std::format("{}[{},{}]", i == 0 ? "" : ",", m_lasso[i], m_lasso[i + 1]);
                }
                run(e, "model.select",
                    std::format("{{\"model\":{},\"by\":\"lasso\",\"lasso\":[{}],\"mode\":\"{}\"}}", d->id,
                                pts, mode));
            }
            m_lasso.clear();
        }
        return;
    }
    if (!ev.left_pressed || !over_view || ev.alt || !d) {
        return; // Alt+LMB orbits the camera
    }

    // A new press in the view.
    const bool pick_colour =
        m_tool == Tool::Eyedropper ||
        (ev.ctrl && (m_tool == Tool::Pencil || m_tool == Tool::Paint || m_tool == Tool::Fill));
    if (pick_colour) {
        ViewportHit h;
        if (pick_at(e, x, y, 0, &h) && h.value != 0) {
            m_color = h.value;
        }
        return;
    }
    switch (m_tool) {
    case Tool::Pencil:
    case Tool::Eraser:
    case Tool::Paint: {
        const model::Part* part = d->model.find_part(d->active_part);
        IVec3 p;
        if (!part) {
            notify(tr("Select a part in the outliner first"), true);
            return;
        }
        if (!brush_target(e, x, y, true, &p)) {
            return;
        }
        if (!run(e, "model.history.begin_group",
                 std::format("{{\"model\":{},\"label\":\"model.brush\"}}", d->id))) {
            return;
        }
        m_stroke = true;
        m_stroke_doc = d->id;
        m_stroke_part = part->id;
        m_stroke_last = p;
        stroke_to(e, p); // the first dab
        break;
    }
    case Tool::Fill: {
        const model::Part* part = d->model.find_part(d->active_part);
        ViewportHit h;
        if (!part || !pick_at(e, x, y, d->active_part, &h)) {
            return;
        }
        const i32 axis = normal_axis(h.normal);
        IVec3 start = h.voxel - part->offset;
        std::string plane;
        if (ev.shift) { // the empty area in front of the face, in that layer
            start = start + h.normal;
            plane = std::format(",\"plane\":\"{}\"", kAxes[axis]);
        } else if (m_fill_layer) {
            plane = std::format(",\"plane\":\"{}\"", kAxes[axis]);
        }
        run(e, "model.flood_fill",
            std::format("{{\"model\":{},\"part\":{},\"start\":{},\"color\":{}{}}}", d->id, part->id,
                        vec3(start), m_color, plane));
        break;
    }
    case Tool::Sculpt:
        sculpt_press(e, ev, x, y);
        break;
    case Tool::SelectBox:
    case Tool::SelectLasso:
        m_tool_drag = true;
        m_drag_x0 = m_drag_x1 = x;
        m_drag_y0 = m_drag_y1 = y;
        m_lasso.assign({x, y});
        break;
    case Tool::Ruler:
        m_ruler = m_ruler_drag = ruler_point(e, x, y, &m_ruler_a);
        m_ruler_b = m_ruler_a;
        break;
    case Tool::SelectWand:
    case Tool::SelectFace:
        select_click(e, x, y, select_mode(ev.shift, ev.ctrl));
        break;
    default:
        break;
    }
}

// ---- overlays ----

void Editor::tool_overlay(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || e.view.rect_w == 0) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (m_tool_drag) {
        const ImU32 fill = IM_COL32(255, 140, 30, 40), line = IM_COL32(255, 160, 60, 230);
        if (m_tool == Tool::SelectBox) {
            const ImVec2 a = to_screen(e, m_drag_x0, m_drag_y0), b = to_screen(e, m_drag_x1, m_drag_y1);
            dl->AddRectFilled(ImMin(a, b), ImMax(a, b), fill);
            dl->AddRect(ImMin(a, b), ImMax(a, b), line, 0.0f, 1.5f);
        } else {
            std::vector<ImVec2> pts;
            for (usize i = 0; i + 1 < m_lasso.size(); i += 2) {
                pts.push_back(to_screen(e, m_lasso[i], m_lasso[i + 1]));
            }
            pts.push_back(to_screen(e, m_drag_x1, m_drag_y1));
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), line, 1.5f, ImDrawFlags_Closed);
        }
        return;
    }
    if (m_tool == Tool::Ruler) {
        const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
        f32 ax, ay, bx, by;
        if (m_ruler && proj.project(m_ruler_a, &ax, &ay) && proj.project(m_ruler_b, &bx, &by)) {
            const ImU32 color = IM_COL32(255, 230, 120, 255);
            const ImVec2 a = to_screen(e, ax, ay), b = to_screen(e, bx, by);
            dl->AddLine(a, b, color, 2);
            dl->AddCircleFilled(a, 4, color);
            dl->AddCircleFilled(b, 4, color);
            const Vec3 v = m_ruler_b - m_ruler_a;
            const f32 len = render::length(v);
            const std::string text =
                std::format("{:.1f}  ({:.2f} {})   X {:.0f}  Y {:.0f}  Z {:.0f}", len,
                            len * d->model.voxel_size, tr("m"), std::abs(v.x), std::abs(v.y), std::abs(v.z));
            const ImVec2 at{(a.x + b.x) * 0.5f + 10, (a.y + b.y) * 0.5f + 6},
                size = ImGui::CalcTextSize(text.c_str());
            dl->AddRectFilled({at.x - 4, at.y - 2}, {at.x + size.x + 4, at.y + size.y + 2},
                              IM_COL32(20, 20, 22, 200), 3);
            dl->AddText(at, color, text.c_str());
        }
        return;
    }
    if (!m_hover.hit && m_tool != Tool::Pencil && !m_stroke) {
        return;
    }
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    if (m_tool == Tool::Sculpt) {
        const bool grab = m_sculpting && m_sculpting_brush == static_cast<u8>(model::SculptBrush::Grab);
        IVec3 p;
        if (m_sculpting) {
            p = m_stroke_last + m_sculpt_offset;
        } else if (m_hover.hit) {
            p = m_hover.voxel;
        } else {
            return;
        }
        // A circle as wide as the brush, facing the camera.
        const ImU32 color = IM_COL32(255, 170, 60, 230);
        Vec3 o0, d0, o1, d1; // left and right edge of the view: their difference points right
        const f32 mid = static_cast<f32>(e.view.rect_h) * 0.5f;
        viewport_ray(e, 0, mid, e.view.rect_w, e.view.rect_h, &o0, &d0);
        viewport_ray(e, static_cast<f32>(e.view.rect_w), mid, e.view.rect_w, e.view.rect_h, &o1, &d1);
        const Vec3 right = render::normalize((o1 + d1) - (o0 + d0)) * static_cast<f32>(m_sculpt_radius);
        auto ring = [&](IVec3 v) {
            const Vec3 centre{static_cast<f32>(v.x) + 0.5f, static_cast<f32>(v.y) + 0.5f,
                              static_cast<f32>(v.z) + 0.5f};
            f32 cx, cy, rx, ry;
            if (proj.project(centre, &cx, &cy) && proj.project(centre + right, &rx, &ry)) {
                const ImVec2 a = to_screen(e, cx, cy), b = to_screen(e, rx, ry);
                dl->AddCircle(a, std::hypot(b.x - a.x, b.y - a.y), color, 48, 1.5f);
                dl->AddCircleFilled(a, 2.0f, color);
                return a;
            }
            return ImVec2(-1, -1);
        };
        const ImVec2 a = ring(p);
        if (grab) {
            dl->AddLine(a, ring(m_sculpt_target + m_sculpt_offset), color, 1.5f);
        }
        return;
    }
    const bool brush = m_tool == Tool::Pencil || m_tool == Tool::Eraser || m_tool == Tool::Paint;
    if (brush) {
        // The brush footprint where the next dab goes.
        IVec3 p;
        if (m_stroke) {
            p = m_stroke_last;
        } else {
            const ImGuiIO& io = ImGui::GetIO();
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            const f32 x =
                (io.MousePos.x - vp->Pos.x) * io.DisplayFramebufferScale.x - static_cast<f32>(e.view.rect_x);
            const f32 y =
                (io.MousePos.y - vp->Pos.y) * io.DisplayFramebufferScale.y - static_cast<f32>(e.view.rect_y);
            if (x < 0 || y < 0 || x >= static_cast<f32>(e.view.rect_w) ||
                y >= static_cast<f32>(e.view.rect_h) || ImGui::GetIO().WantCaptureMouse ||
                !brush_target(e, x, y, true, &p)) {
                return;
            }
        }
        const ImU32 color = m_tool == Tool::Eraser  ? IM_COL32(255, 80, 70, 230)
                            : m_tool == Tool::Paint ? IM_COL32(90, 170, 255, 230)
                                                    : IM_COL32(120, 230, 120, 230);
        const IVec3 r{m_brush_radius, m_brush_radius, m_brush_radius};
        draw_box(e, proj, p - r, p + r, color, 1.5f);
        for (i32 axis = 0; axis < 3; ++axis) { // mirrored footprints, fainter
            if (m_symmetry[axis]) {
                IVec3 q = p;
                comp(q, axis) = -1 - comp(q, axis);
                draw_box(e, proj, q - r, q + r, (color & 0x00FFFFFFu) | 0x80000000u, 1.0f);
            }
        }
        return;
    }
    draw_box(e, proj, m_hover.voxel, m_hover.voxel, IM_COL32(255, 255, 255, 200), 1.5f);
}

// ---- Shift+A primitives and the last operation panel ----

void Editor::add_menu(VfEngine& e) {
    if (m_open_add_menu) {
        ImGui::OpenPopup("##add_menu");
        m_open_add_menu = false;
    }
    if (!ImGui::BeginPopup("##add_menu")) {
        return;
    }
    ImGui::TextDisabled("%s", tr("Add shape"));
    ImGui::Separator();
    for (i32 s = 0; s < static_cast<i32>(std::size(kShapes)); ++s) {
        if (ImGui::MenuItem(tr(kShapeLabels[s]))) {
            model::Document* d = e.models.active();
            const model::Part* part = d ? d->model.find_part(d->active_part) : nullptr;
            if (!part) {
                notify(tr("Select a part in the outliner first"), true);
                break;
            }
            // On the face under the cursor, or on the grid floor at the origin.
            IVec3 at{0, 0, 0};
            if (m_hover.hit) {
                at = m_hover.voxel + m_hover.normal;
            }
            m_last_prim = LastPrimitive{};
            m_last_prim.doc = d->id;
            m_last_prim.part = part->id;
            m_last_prim.shape = s;
            m_last_prim.color = m_color;
            const IVec3 lo{at.x - 4, at.y, at.z - 4};
            m_last_prim.min = lo - part->offset;
            m_last_prim.max = lo + IVec3{7, 7, 7} - part->offset;
            run_primitive(e, false);
            m_last_op_open = true;
        }
    }
    ImGui::EndPopup();
}

void Editor::run_primitive(VfEngine& e, bool replace_last) {
    LastPrimitive& p = m_last_prim;
    model::Document* d = e.models.find(p.doc);
    if (!d) {
        p.valid = false;
        return;
    }
    if (replace_last && !run(e, "model.undo", std::format("{{\"model\":{}}}", d->id))) {
        p.valid = false;
        return;
    }
    std::string params = std::format("{{\"model\":{},\"part\":{},\"shape\":\"{}\",\"min\":{},\"max\":{},"
                                     "\"axis\":\"{}\",\"flip\":{},\"hollow\":{},"
                                     "\"mode\":\"{}\"",
                                     d->id, p.part, kShapes[p.shape], vec3(p.min), vec3(p.max), kAxes[p.axis],
                                     p.flip ? "true" : "false", p.hollow, kModes[p.mode]);
    if (p.mode != 1) {
        params += std::format(",\"color\":{}", p.color);
    }
    params += "}";
    const usize before = d->history.position();
    p.valid = run(e, "model.primitive", params) && d->history.position() == before + 1;
    if (p.valid) {
        p.seq = d->history.steps()[d->history.position() - 1].seq;
    }
}

void Editor::last_op_panel(VfEngine& e) {
    LastPrimitive& p = m_last_prim;
    const model::Document* d = e.models.active();
    // Valid while the primitive is still the newest step of the active model.
    if (!p.valid || !d || d->id != p.doc || d->history.position() == 0 ||
        d->history.position() != d->history.steps().size() ||
        d->history.steps()[d->history.position() - 1].seq != p.seq) {
        p.valid = false;
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 corner{vp->Pos.x + static_cast<f32>(e.view.rect_x) / io.DisplayFramebufferScale.x + 8,
                        vp->Pos.y +
                            static_cast<f32>(e.view.rect_y + static_cast<i32>(e.view.rect_h)) /
                                io.DisplayFramebufferScale.y -
                            8};
    ImGui::SetNextWindowPos(corner, ImGuiCond_Always, ImVec2(0, 1));
    ImGui::SetNextWindowCollapsed(!m_last_op_open, ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
    const std::string title =
        std::format("{} — {} (F9)###last_op", tr("Last operation"), tr(kShapeLabels[p.shape]));
    if (!ImGui::Begin(title.c_str(), nullptr, flags)) {
        m_last_op_open = false;
        ImGui::End();
        return;
    }
    m_last_op_open = true;
    bool changed = false;
    ImGui::PushItemWidth(180);
    if (ImGui::BeginCombo(tr("Shape"), tr(kShapeLabels[p.shape]))) {
        for (i32 s = 0; s < static_cast<i32>(std::size(kShapes)); ++s) {
            if (ImGui::Selectable(tr(kShapeLabels[s]), s == p.shape)) {
                changed |= s != p.shape;
                p.shape = s;
            }
        }
        ImGui::EndCombo();
    }
    i32 lo[3] = {p.min.x, p.min.y, p.min.z}, hi[3] = {p.max.x, p.max.y, p.max.z};
    if (ImGui::DragInt3(tr("From"), lo, 0.2f)) {
        p.min = {lo[0], lo[1], lo[2]};
    }
    m_last_op_dirty |= ImGui::IsItemDeactivatedAfterEdit();
    if (ImGui::DragInt3(tr("To"), hi, 0.2f)) {
        p.max = {hi[0], hi[1], hi[2]};
    }
    m_last_op_dirty |= ImGui::IsItemDeactivatedAfterEdit();
    if (p.shape >= 2) {
        changed |= ImGui::Combo(tr("Axis"), &p.axis, "X\0Y\0Z\0");
        changed |= ImGui::Checkbox(tr("Flip"), &p.flip);
    }
    if (ImGui::SliderInt(tr("Hollow"), &p.hollow, 0, 16)) {
        p.hollow = std::max(0, p.hollow);
    }
    m_last_op_dirty |= ImGui::IsItemDeactivatedAfterEdit();
    if (ImGui::BeginCombo(tr("Mode"), tr(kModeLabels[p.mode]))) {
        for (i32 m = 0; m < 3; ++m) {
            if (ImGui::Selectable(tr(kModeLabels[m]), m == p.mode)) {
                changed |= m != p.mode;
                p.mode = m;
            }
        }
        ImGui::EndCombo();
    }
    if (p.color != m_color && ImGui::Button(tr("Use the current colour"))) {
        p.color = m_color;
        changed = true;
    }
    ImGui::PopItemWidth();
    ImGui::End();
    if (changed || m_last_op_dirty) {
        m_last_op_dirty = false;
        run_primitive(e, true);
    }
}

// ---- selection actions ----

void Editor::extrude(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || d->selection.count() == 0) {
        notify(tr("Extrude: select a face first (F)"), true);
        return;
    }
    IVec3 n = m_face_normal;
    if (n == IVec3{} && m_hover.hit) {
        n = m_hover.normal;
    }
    if (n == IVec3{}) {
        notify(tr("Extrude: point at a face to choose the direction"), true);
        return;
    }
    run(e, "model.transform_selection",
        std::format("{{\"model\":{},\"move\":{},\"copy\":true}}", d->id, vec3(n)));
}

void Editor::paste(VfEngine& e) {
    model::Document* d = e.models.active();
    const model::Part* part = d ? d->model.find_part(d->active_part) : nullptr;
    if (!part) {
        return;
    }
    if (m_hover.hit) { // the clipboard's corner on the face under the cursor
        run(e, "model.paste",
            std::format("{{\"model\":{},\"part\":{},\"at\":{}}}", d->id, part->id,
                        vec3(m_hover.voxel + m_hover.normal - part->offset)));
    } else {
        run(e, "model.paste", std::format("{{\"model\":{},\"part\":{}}}", d->id, part->id));
    }
}

} // namespace vf::editor
