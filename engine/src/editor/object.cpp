// Object mode of the model editor (phase 3 E2.3; chapter 11, "Объекты, сцена, outliner"): parts
// picked and transformed whole, modal G / R / S with axis constraints, typed values and snapping,
// duplicate, separate, join, hide / show, X-Ray, the navigation axis gizmo. Every change is a
// command (source "user"); a modal move is one history group, a rotation or a scale one
// model.part.transform baked into the voxels (ADR-036).
#include "app/engine.h"
#include "editor/editor.h"
#include "model/session.h"
#include "render/math3d.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>

namespace vf::editor {
namespace {

using render::Vec3;

constexpr const char* kAxisNames[] = {"x", "y", "z"};
constexpr ImU32 kAxisColors[] = {IM_COL32(230, 70, 70, 255), IM_COL32(110, 200, 70, 255),
                                 IM_COL32(70, 130, 235, 255)};

std::string vec3(IVec3 v) {
    return std::format("[{},{},{}]", v.x, v.y, v.z);
}

f32 comp(Vec3 v, i32 a) {
    return a == 0 ? v.x : a == 1 ? v.y : v.z;
}

Vec3 axis_vec(i32 a) {
    return {a == 0 ? 1.0f : 0.0f, a == 1 ? 1.0f : 0.0f, a == 2 ? 1.0f : 0.0f};
}

ImVec2 to_screen(const VfEngine& e, f32 x, f32 y) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    return {vp->Pos.x + (static_cast<f32>(e.view.rect_x) + x) / io.DisplayFramebufferScale.x,
            vp->Pos.y + (static_cast<f32>(e.view.rect_y) + y) / io.DisplayFramebufferScale.y};
}

// Ray through view pixel (x, y) hits the plane through `p` with normal `n`.
bool ray_plane(const VfEngine& e, f32 x, f32 y, Vec3 p, Vec3 n, Vec3* out) {
    Vec3 o, d;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &d);
    const f32 dn = render::dot(d, n);
    if (std::abs(dn) < 1e-6f) {
        return false;
    }
    const f32 t = render::dot(p - o, n) / dn;
    *out = o + d * t;
    return true;
}

// Rotates p around `c` by `deg` degrees about axis a (right-hand rule).
Vec3 rotate_about(Vec3 p, Vec3 c, i32 a, f32 deg) {
    const f32 r = deg * 3.14159265f / 180.0f, cs = std::cos(r), sn = std::sin(r);
    const Vec3 q = p - c;
    const i32 u = (a + 1) % 3, v = (a + 2) % 3;
    f32 k[3] = {q.x, q.y, q.z};
    const f32 ku = k[u], kv = k[v];
    k[u] = cs * ku - sn * kv;
    k[v] = sn * ku + cs * kv;
    return Vec3{k[0], k[1], k[2]} + c;
}

void draw_wire(const VfEngine& e, const ViewProjector& proj, const Vec3 corners[8], ImU32 color, f32 thick) {
    ImVec2 s[8];
    for (u32 i = 0; i < 8; ++i) {
        f32 x, y;
        if (!proj.project(corners[i], &x, &y)) {
            return;
        }
        s[i] = to_screen(e, x, y);
    }
    static constexpr u8 kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                         {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (const auto& ed : kEdges) {
        dl->AddLine(s[ed[0]], s[ed[1]], color, thick);
    }
}

void box_corners(const IBox& b, Vec3 out[8]) {
    for (u32 i = 0; i < 8; ++i) {
        out[i] = {static_cast<f32>((i & 1) ? b.max.x + 1 : b.min.x),
                  static_cast<f32>((i & 2) ? b.max.y + 1 : b.min.y),
                  static_cast<f32>((i & 4) ? b.max.z + 1 : b.min.z)};
    }
}

Vec3 box_centre(const IBox& b) {
    return {(static_cast<f32>(b.min.x) + static_cast<f32>(b.max.x) + 1) * 0.5f,
            (static_cast<f32>(b.min.y) + static_cast<f32>(b.max.y) + 1) * 0.5f,
            (static_cast<f32>(b.min.z) + static_cast<f32>(b.max.z) + 1) * 0.5f};
}

// The modal value typed so far, or NaN.
f32 typed(const std::string& s) {
    if (s.empty() || s == "-" || s == "." || s == "-.") {
        return std::nanf("");
    }
    return std::strtof(s.c_str(), nullptr);
}

} // namespace

std::vector<u32> Editor::selected_parts(const VfEngine& e) const {
    std::vector<u32> out;
    const model::Document* d = e.models.active();
    if (!d) {
        return out;
    }
    if (m_part_sel_doc == d->id) {
        for (const u32 id : m_part_sel) {
            if (d->model.find_part(id)) {
                out.push_back(id);
            }
        }
    }
    if (std::find(out.begin(), out.end(), d->active_part) == out.end() &&
        d->model.find_part(d->active_part)) {
        out.push_back(d->active_part); // the active part is always among the selected
    }
    return out;
}

void Editor::set_mode(VfEngine& e, bool object) {
    finish_stroke(e);
    end_modal(e, false);
    m_tool_drag = false;
    if (m_pose_mode) {
        set_pose_mode(e, false);
    }
    m_object_mode = object;
}

void Editor::select_part(VfEngine& e, u32 part, bool add) {
    model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    if (m_part_sel_doc != d->id || !add) {
        m_part_sel.clear();
        m_part_sel_doc = d->id;
    }
    if (part == 0) {
        return;
    }
    auto it = std::find(m_part_sel.begin(), m_part_sel.end(), part);
    if (add && it != m_part_sel.end() && d->active_part == part) {
        m_part_sel.erase(it); // Shift+click on the active part deselects it
        return;
    }
    if (it == m_part_sel.end()) {
        m_part_sel.push_back(part);
    }
    if (d->active_part != part) {
        run(e, "model.part.set", std::format("{{\"model\":{},\"part\":{},\"active\":true}}", d->id, part));
    }
}

void Editor::hide_parts(VfEngine& e, int how) {
    model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    const std::vector<u32> sel = selected_parts(e);
    std::vector<std::pair<u32, bool>> changes;
    for (const model::Part& p : d->model.parts) {
        const bool selected = std::find(sel.begin(), sel.end(), p.id) != sel.end();
        const bool visible = how == 2   ? true
                             : how == 0 ? (selected ? false : p.visible)
                                        : (selected ? p.visible : false);
        if (visible != p.visible) {
            changes.emplace_back(p.id, visible);
        }
    }
    if (changes.empty()) {
        return;
    }
    run(e, "model.history.begin_group", std::format("{{\"model\":{},\"label\":\"model.part.set\"}}", d->id));
    for (const auto& [id, visible] : changes) {
        run(e, "model.part.set",
            std::format("{{\"model\":{},\"part\":{},\"visible\":{}}}", d->id, id,
                        visible ? "true" : "false"));
    }
    run(e, "model.history.end_group", std::format("{{\"model\":{}}}", d->id));
}

void Editor::delete_parts(VfEngine& e) {
    model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    const std::vector<u32> sel = selected_parts(e);
    if (sel.size() >= d->model.parts.size()) {
        notify(tr("A model keeps at least one part"), true);
        return;
    }
    run(e, "model.history.begin_group",
        std::format("{{\"model\":{},\"label\":\"model.part.remove\"}}", d->id));
    for (const u32 id : sel) {
        run(e, "model.part.remove", std::format("{{\"model\":{},\"part\":{}}}", d->id, id));
    }
    run(e, "model.history.end_group", std::format("{{\"model\":{}}}", d->id));
    m_part_sel.clear();
}

void Editor::join_parts(VfEngine& e) {
    model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    std::string ids;
    for (const u32 id : selected_parts(e)) {
        if (id != d->active_part) {
            ids += std::format("{}{}", ids.empty() ? "" : ",", id);
        }
    }
    if (ids.empty()) {
        notify(tr("Join: Shift+click the parts to join into the active one"), true);
        return;
    }
    if (run(e, "model.part.join", std::format("{{\"model\":{},\"parts\":[{}]}}", d->id, ids))) {
        m_part_sel.clear();
    }
}

void Editor::apply_part_transform(VfEngine& e, const std::string& params) {
    model::Document* d = e.models.active();
    if (d) {
        run(e, "model.part.transform",
            std::format("{{\"model\":{},\"part\":{},{}}}", d->id, d->active_part, params));
    }
}

// ---- modal G / R / S ----

void Editor::begin_modal(VfEngine& e, u8 kind, const platform::WindowEvents& ev) {
    if (m_pose_mode) {
        begin_pose_modal(e, kind, ev);
        return;
    }
    model::Document* d = e.models.active();
    const model::Part* part = d ? d->model.find_part(d->active_part) : nullptr;
    if (!part || e.view.rect_w == 0) {
        return;
    }
    finish_stroke(e);
    m_modal_edit = !m_object_mode;
    IBox box;
    if (m_modal_edit) {
        const model::Part* sp = d->model.find_part(d->selection.part);
        if (d->selection.count() == 0 || !sp) {
            notify(tr("Select voxels first, or press Tab for Object mode"), true);
            return;
        }
        if (kind == kModalScale) {
            notify(tr("Scale works on whole parts: press Tab for Object mode"), true);
            return;
        }
        const IBox b = d->selection.mask.bounds();
        box = {b.min + sp->offset, b.max + sp->offset};
    } else {
        const IBox b = part->volume.bounds();
        if (b.empty() && kind != kModalMove) {
            notify(tr("The part is empty"), true);
            return;
        }
        box = b.empty() ? IBox{part->offset, part->offset} : IBox{b.min + part->offset, b.max + part->offset};
    }
    m_modal = kind;
    m_modal_axis = -1;
    m_modal_number.clear();
    m_modal_x0 = ev.mouse_x - static_cast<f32>(e.view.rect_x);
    m_modal_y0 = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    m_modal_box = box;
    m_modal_pivot = box_centre(box);
    if (!m_modal_edit && kind != kModalMove) { // where model.part.transform turns the part
        const model::Bone* bone = d->model.rig.find_bone(model::part_bone(d->model, *part));
        if (part->has_pivot) {
            m_modal_pivot = Vec3{part->pivot[0], part->pivot[1], part->pivot[2]} +
                            Vec3{static_cast<f32>(part->offset.x), static_cast<f32>(part->offset.y),
                                 static_cast<f32>(part->offset.z)};
        } else if (bone) {
            m_modal_pivot = {bone->head[0], bone->head[1], bone->head[2]};
        }
    }
    m_modal_applied = {};
    m_modal_degrees = 0;
    m_modal_scale = 1;
    m_modal_doc = d->id;
    m_modal_history = d->history.position();
    m_modal_offsets.clear();
    if (kind == kModalMove) {
        if (!m_modal_edit) {
            for (const u32 id : selected_parts(e)) {
                m_modal_offsets.emplace_back(id, d->model.find_part(id)->offset);
            }
        }
        if (!run(e, "model.history.begin_group", std::format("{{\"model\":{},\"label\":\"move\"}}", d->id))) {
            m_modal = kModalNone;
        }
    }
}

void Editor::update_modal(VfEngine& e, const platform::WindowEvents& ev) {
    model::Document* d = e.models.find(m_modal_doc);
    if (!d || d != e.models.active()) {
        end_modal(e, false);
        return;
    }
    // Keys: axis, typed value, confirm, cancel.
    for (u32 i = 0; i < ev.key_count; ++i) {
        const platform::KeyPress k = ev.keys[i];
        switch (k.key) {
        case platform::Key::X:
        case platform::Key::Y:
        case platform::Key::Z: {
            const i32 a = static_cast<i32>(k.key) - static_cast<i32>(platform::Key::X);
            m_modal_axis = m_modal_axis == a ? -1 : a; // pressing it again frees the axis
            break;
        }
        case platform::Key::Minus:
        case platform::Key::KpMinus:
            m_modal_number =
                m_modal_number.starts_with('-') ? m_modal_number.substr(1) : "-" + m_modal_number;
            break;
        case platform::Key::Period:
        case platform::Key::KpPeriod:
            if (m_modal_number.find('.') == std::string::npos) {
                m_modal_number += '.';
            }
            break;
        case platform::Key::Backspace:
            if (!m_modal_number.empty()) {
                m_modal_number.pop_back();
            }
            break;
        case platform::Key::Enter:
        case platform::Key::KpEnter:
            apply_modal(e, ev); // digits typed in this very poll count too
            end_modal(e, true);
            return;
        case platform::Key::Escape:
            end_modal(e, false);
            return;
        default:
            if (k.key >= platform::Key::D0 && k.key <= platform::Key::D9) {
                m_modal_number +=
                    static_cast<char>('0' + (static_cast<i32>(k.key) - static_cast<i32>(platform::Key::D0)));
            } else if (k.key >= platform::Key::Kp0 && k.key <= platform::Key::Kp9) {
                m_modal_number +=
                    static_cast<char>('0' + (static_cast<i32>(k.key) - static_cast<i32>(platform::Key::Kp0)));
            }
            break;
        }
    }
    if (ev.left_pressed) {
        end_modal(e, true);
        return;
    }
    if (ev.right_pressed) {
        end_modal(e, false);
        return;
    }
    apply_modal(e, ev);
}

// Shows the value typed so far, or the one under the mouse.
void Editor::apply_modal(VfEngine& e, const platform::WindowEvents& ev) {
    model::Document* d = e.models.find(m_modal_doc);
    if (m_modal_pose) {
        update_pose_modal(e, ev, typed(m_modal_number));
        return;
    }
    const f32 x = ev.mouse_x - static_cast<f32>(e.view.rect_x);
    const f32 y = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    const Vec3 fwd = e.view.camera.forward();
    const f32 num = typed(m_modal_number);
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    if (m_modal == kModalMove) {
        IVec3 delta{};
        if (!std::isnan(num)) {
            const i32 a = m_modal_axis < 0 ? 0 : m_modal_axis;
            const i32 n = static_cast<i32>(std::lround(num));
            delta = {a == 0 ? n : 0, a == 1 ? n : 0, a == 2 ? n : 0};
        } else {
            // Free: in the plane facing the camera; on an axis: in the plane through the axis that
            // faces the camera most.
            Vec3 n = fwd;
            if (m_modal_axis >= 0) {
                const Vec3 a = axis_vec(m_modal_axis);
                const Vec3 c = render::cross(a, render::cross(fwd, a));
                n = render::length(c) > 1e-4f ? render::normalize(c) : fwd;
            }
            Vec3 p0, p1;
            if (ray_plane(e, m_modal_x0, m_modal_y0, m_modal_pivot, n, &p0) &&
                ray_plane(e, x, y, m_modal_pivot, n, &p1)) {
                const Vec3 dv = p1 - p0;
                delta = {static_cast<i32>(std::lround(dv.x)), static_cast<i32>(std::lround(dv.y)),
                         static_cast<i32>(std::lround(dv.z))};
                if (m_modal_axis >= 0) {
                    delta = {m_modal_axis == 0 ? delta.x : 0, m_modal_axis == 1 ? delta.y : 0,
                             m_modal_axis == 2 ? delta.z : 0};
                }
            }
        }
        if (!(delta == m_modal_applied)) {
            if (m_modal_edit) {
                if (run(e, "model.transform_selection",
                        std::format("{{\"model\":{},\"move\":{}}}", d->id, vec3(delta - m_modal_applied)))) {
                    m_modal_applied = delta;
                }
            } else {
                for (const auto& [id, start] : m_modal_offsets) {
                    run(e, "model.part.set",
                        std::format("{{\"model\":{},\"part\":{},\"offset\":{}}}", d->id, id,
                                    vec3(start + delta)));
                }
                m_modal_applied = delta;
            }
        }
        return;
    }
    // Rotate / scale: preview only, applied once on confirm.
    f32 cx = 0, cy = 0;
    if (!proj.project(m_modal_pivot, &cx, &cy)) {
        return;
    }
    if (m_modal == kModalRotate) {
        if (!std::isnan(num)) {
            m_modal_degrees = num;
        } else {
            const f32 a0 = std::atan2(-(m_modal_y0 - cy), m_modal_x0 - cx);
            const f32 a1 = std::atan2(-(y - cy), x - cx);
            f32 deg = (a1 - a0) * 180.0f / 3.14159265f; // counterclockwise on screen
            deg = std::remainder(deg, 360.0f);
            const i32 axis = m_modal_axis >= 0 ? m_modal_axis
                             : (std::abs(fwd.x) >= std::abs(fwd.y) && std::abs(fwd.x) >= std::abs(fwd.z)) ? 0
                             : std::abs(fwd.y) >= std::abs(fwd.z)                                         ? 1
                                                                                                          : 2;
            if (comp(fwd, axis) > 0) {
                deg = -deg; // the axis points away from the viewer
            }
            const f32 step = m_modal_edit ? 90.0f
                             : ev.ctrl    ? 1.0f
                                          : 15.0f; // voxel selections turn by quarters
            m_modal_degrees = std::round(deg / step) * step;
        }
    } else {
        if (!std::isnan(num)) {
            m_modal_scale = num;
        } else {
            const f32 d0 = std::hypot(m_modal_x0 - cx, m_modal_y0 - cy), d1 = std::hypot(x - cx, y - cy);
            const f32 step = ev.ctrl ? 0.05f : 0.25f;
            m_modal_scale = std::max(step, std::round(d1 / std::max(d0, 1.0f) / step) * step);
        }
    }
}

void Editor::end_modal(VfEngine& e, bool confirm) {
    if (m_modal == kModalNone) {
        return;
    }
    const u8 kind = m_modal;
    m_modal = kModalNone;
    const bool after_duplicate = m_duplicate_move;
    m_duplicate_move = false;
    model::Document* d = e.models.find(m_modal_doc);
    if (!d) {
        m_modal_pose = false;
        return;
    }
    if (m_modal_pose) {
        end_pose_modal(e, kind, confirm);
        return;
    }
    if (kind == kModalMove) {
        run(e, "model.history.end_group", std::format("{{\"model\":{}}}", d->id));
        if (!confirm && d->history.position() > m_modal_history) {
            run(e, "model.undo", std::format("{{\"model\":{}}}", d->id));
        }
        // Shift+R repeats the whole move (and the duplicate before it), not its last step.
        if (confirm && !(m_modal_applied == IVec3{})) {
            if (m_modal_edit) {
                m_repeat = {RepeatOp::Command,
                            "model.transform_selection",
                            std::format("{{\"model\":{},\"move\":{}}}", d->id, vec3(m_modal_applied)),
                            {}};
            } else {
                m_repeat = {
                    after_duplicate ? RepeatOp::DuplicateMove : RepeatOp::MoveParts, {}, {}, m_modal_applied};
            }
        }
        return;
    }
    if (!confirm) {
        return;
    }
    const i32 axis = m_modal_axis >= 0 ? m_modal_axis : 1;
    if (kind == kModalRotate) {
        if (m_modal_degrees == 0) {
            return;
        }
        i32 view_axis = axis;
        if (m_modal_axis < 0) {
            const Vec3 fwd = e.view.camera.forward();
            view_axis = (std::abs(fwd.x) >= std::abs(fwd.y) && std::abs(fwd.x) >= std::abs(fwd.z)) ? 0
                        : std::abs(fwd.y) >= std::abs(fwd.z)                                       ? 1
                                                                                                   : 2;
        }
        if (m_modal_edit) {
            i32 turns = static_cast<i32>(std::lround(m_modal_degrees / 90.0f)) % 4; // a typed 270 or 720 too
            turns = turns == 3 ? -1 : turns == -3 ? 1 : turns;
            if (turns % 4 != 0) {
                run(e, "model.transform_selection",
                    std::format("{{\"model\":{},\"rotate\":\"{}\",\"turns\":{}}}", d->id,
                                kAxisNames[view_axis], turns));
            }
        } else {
            apply_part_transform(
                e, std::format("\"axis\":\"{}\",\"degrees\":{}", kAxisNames[view_axis], m_modal_degrees));
        }
        return;
    }
    if (m_modal_scale == 1 || m_modal_scale <= 0) {
        return;
    }
    if (m_modal_axis < 0) {
        apply_part_transform(e, std::format("\"scale\":{}", m_modal_scale));
    } else {
        f32 s[3] = {1, 1, 1};
        s[m_modal_axis] = m_modal_scale;
        apply_part_transform(e, std::format("\"scale\":[{},{},{}]", s[0], s[1], s[2]));
    }
}

// ---- keys ----

// ---- mouse ----

bool Editor::object_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    if (m_modal != kModalNone) {
        update_modal(e, ev);
        return true;
    }
    cursor_input(e, ev, over_view);
    if (m_pose_mode) {
        pose_input(e, ev, over_view);
        return true;
    }
    if (!m_object_mode) {
        return false;
    }
    if (ev.left_pressed && over_view && !ev.alt) {
        ViewportHit h;
        if (pick_at(e, ev.mouse_x - static_cast<f32>(e.view.rect_x),
                    ev.mouse_y - static_cast<f32>(e.view.rect_y), 0, &h) &&
            h.part) {
            select_part(e, h.part->id, ev.shift);
        } else if (!ev.shift) {
            select_part(e, 0, false);
        }
    }
    return true; // Object mode: no voxel tools
}

// ---- overlays ----

void Editor::object_overlay(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || e.view.rect_w == 0) {
        return;
    }
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    Vec3 c[8];
    if (!m_modal_pose && (m_modal == kModalRotate || m_modal == kModalScale)) {
        box_corners(m_modal_box, c);
        const i32 axis = m_modal_axis;
        for (Vec3& p : c) {
            if (m_modal == kModalRotate) {
                i32 a = axis;
                if (a < 0) {
                    const Vec3 fwd = e.view.camera.forward();
                    a = (std::abs(fwd.x) >= std::abs(fwd.y) && std::abs(fwd.x) >= std::abs(fwd.z)) ? 0
                        : std::abs(fwd.y) >= std::abs(fwd.z)                                       ? 1
                                                                                                   : 2;
                }
                p = rotate_about(p, m_modal_pivot, a, m_modal_degrees);
            } else {
                const Vec3 q = p - m_modal_pivot;
                const f32 s = m_modal_scale;
                p = m_modal_pivot + Vec3{axis < 0 || axis == 0 ? q.x * s : q.x,
                                         axis < 0 || axis == 1 ? q.y * s : q.y,
                                         axis < 0 || axis == 2 ? q.z * s : q.z};
            }
        }
        draw_wire(e, proj, c, IM_COL32(255, 200, 80, 255), 2.0f);
    }
    if (m_modal != kModalNone) {
        // The constraint axis through the pivot, and the value next to the mouse.
        if (m_modal_axis >= 0) {
            const Vec3 a = axis_vec(m_modal_axis) * 1000.0f;
            f32 x0, y0, x1, y1;
            if (proj.project(m_modal_pivot - a, &x0, &y0) && proj.project(m_modal_pivot + a, &x1, &y1)) {
                ImGui::GetBackgroundDrawList()->AddLine(to_screen(e, x0, y0), to_screen(e, x1, y1),
                                                        kAxisColors[m_modal_axis], 1.5f);
            }
        }
        std::string text;
        const char* ax = m_modal_axis >= 0 ? (m_modal_axis == 0   ? " X"
                                              : m_modal_axis == 1 ? " Y"
                                                                  : " Z")
                                           : "";
        if (m_modal_pose) {
            text = std::format("{}{}: {}",
                               tr(m_modal == kModalMove     ? "Move"
                                  : m_modal == kModalRotate ? "Rotate"
                                                            : "Scale"),
                               ax, m_modal_text);
        } else if (m_modal == kModalMove) {
            text = std::format("{}{}: {}, {}, {}", tr("Move"), ax, m_modal_applied.x, m_modal_applied.y,
                               m_modal_applied.z);
        } else if (m_modal == kModalRotate) {
            text = std::format("{}{}: {:.0f}°", tr("Rotate"), ax, m_modal_degrees);
        } else {
            text = std::format("{}{}: {:.2f}", tr("Scale"), ax, m_modal_scale);
        }
        if (!m_modal_number.empty()) {
            text += std::format("  [{}]", m_modal_number);
        }
        const ImVec2 mp = ImGui::GetIO().MousePos;
        ImGui::GetForegroundDrawList()->AddText(ImVec2(mp.x + 16, mp.y + 12), IM_COL32(255, 230, 160, 255),
                                                text.c_str());
    }
    if (!m_object_mode) {
        return;
    }
    // Selected parts: their bounds, the active one brighter.
    for (const u32 id : selected_parts(e)) {
        const model::Part* p = d->model.find_part(id);
        const IBox b = p ? p->shown().bounds() : IBox{};
        if (!p || b.empty() || !p->visible) {
            continue;
        }
        box_corners({b.min + p->offset, b.max + p->offset}, c);
        draw_wire(e, proj, c,
                  id == d->active_part ? IM_COL32(255, 170, 60, 255) : IM_COL32(220, 120, 40, 200),
                  id == d->active_part ? 2.0f : 1.2f);
        f32 px, py; // the point it turns about
        if (id == d->active_part && p->has_pivot &&
            proj.project({p->pivot[0] + static_cast<f32>(p->offset.x),
                          p->pivot[1] + static_cast<f32>(p->offset.y),
                          p->pivot[2] + static_cast<f32>(p->offset.z)},
                         &px, &py)) {
            ImGui::GetBackgroundDrawList()->AddCircleFilled(to_screen(e, px, py), 5,
                                                            IM_COL32(255, 200, 80, 255));
        }
    }
}

void Editor::local_view(VfEngine& e) {
    std::string ids;
    if (e.view.local.empty()) {
        for (const u32 id : selected_parts(e)) {
            ids += std::format("{}{}", ids.empty() ? "" : ",", id);
        }
    }
    run(e, "view.options", std::format("{{\"local\":[{}]}}", ids));
}

// ---- navigation gizmo ----

bool Editor::axis_gizmo(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    if (e.view.rect_w == 0) {
        return false;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const f32 sx = io.DisplayFramebufferScale.x;
    const f32 radius = 42.0f;
    const ImVec2 centre =
        to_screen(e, static_cast<f32>(e.view.rect_w) - (radius + 14) * sx, (radius + 14) * sx);
    const render::Mat4 view = e.view.camera.view();
    struct Dot {
        ImVec2 pos;
        f32 depth;
        i32 axis;
        bool positive;
    };
    Dot dots[6];
    for (i32 i = 0; i < 6; ++i) {
        const i32 a = i / 2;
        const bool pos = (i % 2) == 0;
        const Vec3 v = axis_vec(a) * (pos ? 1.0f : -1.0f);
        const render::Vec4 c = view * render::Vec4{v.x, v.y, v.z, 0.0f}; // camera space, rotation only
        dots[i] = {ImVec2(centre.x + c.x * radius, centre.y - c.y * radius), c.z, a, pos};
    }
    std::sort(std::begin(dots), std::end(dots), [](const Dot& l, const Dot& r) { return l.depth < r.depth; });
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCircleFilled(centre, radius + 12, IM_COL32(40, 40, 44, 90));
    const ImVec2 mouse = io.MousePos;
    i32 hovered = -1;
    for (i32 i = 5; i >= 0; --i) { // the nearest dot wins the mouse
        const f32 dx = mouse.x - dots[i].pos.x, dy = mouse.y - dots[i].pos.y;
        if (over_view && dx * dx + dy * dy <= 81.0f) {
            hovered = i;
            break;
        }
    }
    for (i32 i = 0; i < 6; ++i) {
        const Dot& dt = dots[i];
        const ImU32 col = kAxisColors[dt.axis];
        if (dt.positive) {
            dl->AddLine(centre, dt.pos, col, 2.0f);
            dl->AddCircleFilled(dt.pos, 9.0f, col);
            const char label[2] = {static_cast<char>('X' + dt.axis), 0};
            const ImVec2 ts = ImGui::CalcTextSize(label);
            dl->AddText(ImVec2(dt.pos.x - ts.x * 0.5f, dt.pos.y - ts.y * 0.5f), IM_COL32(20, 20, 20, 255),
                        label);
        } else {
            dl->AddCircleFilled(dt.pos, 7.0f, (col & 0x00FFFFFFu) | 0x70000000u);
        }
        if (i == hovered) {
            dl->AddCircle(dt.pos, 10.5f, IM_COL32(255, 255, 255, 230), 0, 1.5f);
        }
    }
    if (hovered < 0 || !ev.left_pressed) {
        return false;
    }
    using V = render::OrbitCamera::View;
    const Dot& dt = dots[hovered];
    const V v = dt.axis == 0 ? V::Right : dt.axis == 1 ? V::Top : V::Front;
    e.view.camera.set_view(v, !dt.positive);
    return true;
}

// ---- panel ----

void Editor::object_panel(VfEngine& e) {
    model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    const std::vector<u32> sel = selected_parts(e);
    ImGui::Text("%s: %zu", tr("Selected"), sel.size());
    if (ImGui::Button(tr("Duplicate"))) {
        run(e, "model.part.duplicate", std::format("{{\"model\":{}}}", d->id));
    }
    tip(tr("Copy the active part"), Action::Duplicate);
    ImGui::SameLine();
    if (ImGui::Button(tr("Join"))) {
        join_parts(e);
    }
    tip(tr("Join the selected parts into the active one"), Action::Join);
    ImGui::SameLine();
    if (ImGui::Button(std::format("{}##parts", tr("Delete")).c_str())) {
        delete_parts(e);
    }
    tip(nullptr, Action::DeleteParts);
    if (ImGui::Button(tr("Hide"))) {
        hide_parts(e, 0);
    }
    tip(nullptr, Action::Hide);
    ImGui::SameLine();
    if (ImGui::Button(tr("Show all"))) {
        hide_parts(e, 2);
    }
    tip(nullptr, Action::ShowAll);
    ImGui::Separator();
    ImGui::TextDisabled("%s", tr("Transform the active part"));
    static const char* kAxisLabels = "X\0Y\0Z\0";
    ImGui::SetNextItemWidth(60);
    ImGui::Combo("##rot_axis", &m_xf_axis, kAxisLabels);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    ImGui::DragFloat("##rot_deg", &m_xf_degrees, 1.0f, -360.0f, 360.0f, "%.0f°");
    ImGui::SameLine();
    if (ImGui::Button(tr("Rotate"))) {
        apply_part_transform(
            e, std::format("\"axis\":\"{}\",\"degrees\":{}", kAxisNames[m_xf_axis], m_xf_degrees));
    }
    tip(tr("Turns the voxels of the active part about its pivot, the joint of its bone or its centre"),
        Action::None, "model.part.transform");
    ImGui::SetNextItemWidth(136);
    ImGui::DragFloat("##scale", &m_xf_scale, 0.05f, 1.0f / 64.0f, 64.0f, "x %.2f");
    ImGui::SameLine();
    if (ImGui::Button(tr("Scale"))) {
        apply_part_transform(e, std::format("\"scale\":{}", m_xf_scale));
    }
    tip(nullptr, Action::None, "model.part.transform");
    ImGui::TextUnformatted(tr("Mirror"));
    for (i32 a = 0; a < 3; ++a) {
        ImGui::SameLine();
        if (ImGui::Button(std::format("{}##mirror", static_cast<char>('X' + a)).c_str())) {
            apply_part_transform(e, std::format("\"mirror\":\"{}\"", kAxisNames[a]));
        }
    }
}

} // namespace vf::editor
