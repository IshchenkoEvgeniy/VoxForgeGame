// Pose mode of the model editor (phase 3 E4.1; ADR-049): bones over the model, selection, modal
// G / R / S on bones, keys from the pose, the skeleton panel, the 3D cursor. Every change is a command:
// model.bone.*, model.pose.set, model.key.set; a transform is one undo step.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "model/session.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>

namespace vf::editor {
namespace {

using model::Affine;
using model::Bone;
using model::BonePose;
using model::Channel;
using V3 = model::Vec3;
using render::Vec3;

constexpr Channel kChannels[] = {Channel::Location, Channel::Rotation, Channel::Scale};

std::string vec(const V3& v) {
    return std::format("[{},{},{}]", v[0], v[1], v[2]);
}
Vec3 to_vec(const V3& v) {
    return {v[0], v[1], v[2]};
}
V3 from_vec(Vec3 v) {
    return {v.x, v.y, v.z};
}

ImVec2 to_screen(const VfEngine& e, f32 x, f32 y) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    return {vp->Pos.x + (static_cast<f32>(e.view.rect_x) + x) / io.DisplayFramebufferScale.x,
            vp->Pos.y + (static_cast<f32>(e.view.rect_y) + y) / io.DisplayFramebufferScale.y};
}

// The rotation in a matrix that may also scale: its columns made perpendicular and unit.
Affine rotation_of(const Affine& a) {
    Vec3 c[3];
    for (usize i = 0; i < 3; ++i) {
        c[i] = {a.m[0][i], a.m[1][i], a.m[2][i]};
    }
    c[0] = render::normalize(c[0]);
    c[1] = render::normalize(c[1] - c[0] * render::dot(c[0], c[1]));
    c[2] = render::cross(c[0], c[1]);
    Affine r;
    for (usize i = 0; i < 3; ++i) {
        r.m[0][i] = c[i].x;
        r.m[1][i] = c[i].y;
        r.m[2][i] = c[i].z;
    }
    return r;
}

// Right-hand turn by `deg` about the unit axis `n`.
Affine axis_turn(Vec3 n, f32 deg) {
    const f32 r = deg * 3.14159265f / 180.0f, c = std::cos(r), s = std::sin(r), t = 1 - c;
    Affine a;
    a.m[0][0] = t * n.x * n.x + c, a.m[0][1] = t * n.x * n.y - s * n.z, a.m[0][2] = t * n.x * n.z + s * n.y;
    a.m[1][0] = t * n.x * n.y + s * n.z, a.m[1][1] = t * n.y * n.y + c, a.m[1][2] = t * n.y * n.z - s * n.x;
    a.m[2][0] = t * n.x * n.z - s * n.y, a.m[2][1] = t * n.y * n.z + s * n.x, a.m[2][2] = t * n.z * n.z + c;
    return a;
}

bool ray_plane(const VfEngine& e, f32 x, f32 y, Vec3 p, Vec3 n, Vec3* out) {
    Vec3 o, d;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &d);
    const f32 dn = render::dot(d, n);
    if (std::abs(dn) < 1e-6f) {
        return false;
    }
    *out = o + d * (render::dot(p - o, n) / dn);
    return true;
}

usize bone_at(const model::Rig& rig, u32 id) {
    for (usize i = 0; i < rig.bones.size(); ++i) {
        if (rig.bones[i].id == id) {
            return i;
        }
    }
    return rig.bones.size();
}

} // namespace

std::vector<u32> Editor::selected_bones(const VfEngine& e) const {
    std::vector<u32> out;
    const model::Document* d = e.models.active();
    for (const u32 id : m_bone_sel) {
        if (d && m_bone_sel_doc == d->id && d->model.rig.find_bone(id)) {
            out.push_back(id);
        }
    }
    return out;
}

u32 Editor::active_bone(const VfEngine& e) const {
    const std::vector<u32> sel = selected_bones(e);
    return sel.empty() ? 0 : sel.back();
}

void Editor::select_bone(VfEngine& e, u32 bone, bool add) {
    const model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    if (!add || m_bone_sel_doc != d->id) {
        m_bone_sel.clear();
    }
    m_bone_sel_doc = d->id;
    const usize erased = std::erase(m_bone_sel, bone);
    if (bone != 0 && !(add && erased > 0)) {
        m_bone_sel.push_back(bone); // the last one is the active bone
    }
}

void Editor::set_pose_mode(VfEngine& e, bool on) {
    if (m_pose_mode == on) {
        return;
    }
    end_pose_drag(e);
    m_pose_mode = false; // set_mode() leaves Pose mode through this function
    set_mode(e, false);
    m_pose_mode = on;
    run(e, "view.timeline", on ? "{\"pose\":true}" : "{\"pose\":false,\"play\":false}");
}

void Editor::end_pose_drag(VfEngine& e) {
    if (m_pose_group != 0) {
        const u32 doc = m_pose_group;
        m_pose_group = 0;
        run(e, "model.history.end_group", std::format("{{\"model\":{}}}", doc));
    }
}

// Keys of the current pose on the shown frame. `channels`: bit per Channel.
void Editor::insert_keys(VfEngine& e, u32 channels) {
    const model::Document* d = e.models.active();
    const model::Clip* c = d ? d->model.rig.find_clip(d->clip) : nullptr;
    std::string keys;
    if (!c) {
        notify(tr("Add a clip in the Timeline first"), true);
        return;
    }
    const i32 frame = static_cast<i32>(std::lround(d->frame));
    for (const u32 id : selected_bones(e)) {
        const BonePose p = d->pose.get(id);
        for (const Channel ch : kChannels) {
            if ((channels & 1u << static_cast<u32>(ch)) != 0) {
                keys += std::format("{}{{\"bone\":{},\"channel\":\"{}\",\"frame\":{},\"value\":{}}}",
                                    keys.empty() ? "" : ",", id, model::channel_name(ch), frame,
                                    vec(p.channel(ch)));
            }
        }
    }
    if (keys.empty()) {
        notify(tr("Select a bone first"), true);
        return;
    }
    run(e, "model.key.set", std::format("{{\"model\":{},\"clip\":{},\"keys\":[{}]}}", d->id, c->id, keys));
}

void Editor::add_bone(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    std::string name = "bone";
    for (u32 n = 1; d->model.rig.find_bone(name); ++n) {
        name = std::format("bone.{:03}", n);
    }
    const V3 h = e.view.cursor;
    if (run(e, "model.bone.add",
            std::format("{{\"model\":{},\"name\":\"{}\",\"parent\":{},\"head\":{},\"tail\":{}}}", d->id, name,
                        active_bone(e), vec(h), vec({h[0], h[1] + 8, h[2]})))) {
        select_bone(e, d->model.rig.bones.back().id, false);
    }
}

void Editor::delete_bones(VfEngine& e) {
    const model::Document* d = e.models.active();
    const std::vector<u32> sel = selected_bones(e);
    if (!d || sel.empty()) {
        return;
    }
    const u32 doc = d->id;
    run(e, "model.history.begin_group", std::format("{{\"model\":{},\"label\":\"model.bone.remove\"}}", doc));
    for (const u32 id : sel) {
        run(e, "model.bone.remove", std::format("{{\"model\":{},\"bone\":{}}}", doc, id));
    }
    run(e, "model.history.end_group", std::format("{{\"model\":{}}}", doc));
    m_bone_sel.clear();
}

void Editor::reset_pose(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    std::string ids;
    for (const u32 id : selected_bones(e)) {
        ids += std::format("{}{}", ids.empty() ? "" : ",", id);
    }
    run(e, "model.pose.reset",
        ids.empty() ? std::format("{{\"model\":{}}}", d->id)
                    : std::format("{{\"model\":{},\"bones\":[{}]}}", d->id, ids));
}

// The selected bones take the mirrored pose of the other side; without a selection the pose is flipped.
void Editor::mirror_pose(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || d->model.rig.bones.empty()) {
        return;
    }
    std::string ids;
    for (const u32 id : selected_bones(e)) {
        ids += std::format("{}{}", ids.empty() ? "" : ",", id);
    }
    // The pose and its keys are one undo step.
    const u32 doc = d->id;
    const bool group =
        m_auto_key && run(e, "model.history.begin_group",
                          std::format("{{\"model\":{},\"label\":\"model.pose.mirror\"}}", doc));
    if (run(e, "model.pose.mirror",
            ids.empty() ? std::format("{{\"model\":{}}}", doc)
                        : std::format("{{\"model\":{},\"bones\":[{}]}}", doc, ids)) &&
        m_auto_key) {
        insert_keys(e, 7);
    }
    if (group) {
        run(e, "model.history.end_group", std::format("{{\"model\":{}}}", doc));
    }
}

// ---- modal transforms ----

void Editor::begin_pose_modal(VfEngine& e, u8 kind, const platform::WindowEvents& ev) {
    const model::Document* d = e.models.active();
    const std::vector<u32> sel = selected_bones(e);
    if (!d || sel.empty() || e.view.rect_w == 0) {
        notify(tr("Select a bone first"), true);
        return;
    }
    if (e.view.playing) {
        run(e, "view.timeline", "{\"play\":false}");
    }
    const model::Rig& rig = d->model.rig;
    std::vector<Affine> m;
    model::bone_matrices(rig, d->pose, &m);
    m_pose_start.clear();
    for (const u32 id : sel) {
        const Bone* b = rig.find_bone(id);
        // A bone under another selected one is carried by it.
        const bool carried =
            std::any_of(sel.begin(), sel.end(), [&](u32 o) { return o != id && rig.below(id, o); });
        if (!carried || kind == kModalScale) {
            const usize up = bone_at(rig, b->parent);
            m_pose_start.push_back({d->pose.get(id), up < m.size() ? m[up] : Affine{}});
        }
    }
    const usize active = bone_at(rig, sel.back());
    m_modal = kind;
    m_modal_pose = true;
    m_modal_edit = false;
    m_modal_axis = -1;
    m_modal_number.clear();
    m_modal_x0 = ev.mouse_x - static_cast<f32>(e.view.rect_x);
    m_modal_y0 = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    m_modal_pivot = to_vec(m[active].point(rig.bones[active].head));
    m_modal_doc = d->id;
    m_modal_history = d->history.position();
    m_modal_sent.clear();
    m_modal_text.clear();
    if (!run(e, "model.history.begin_group", std::format("{{\"model\":{},\"label\":\"pose\"}}", d->id))) {
        m_modal = kModalNone;
        m_modal_pose = false;
    }
}

// `number`: typed value or NaN.
void Editor::update_pose_modal(VfEngine& e, const platform::WindowEvents& ev, f32 number) {
    const f32 x = ev.mouse_x - static_cast<f32>(e.view.rect_x);
    const f32 y = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    const Vec3 fwd = e.view.camera.forward();
    const Vec3 axis{m_modal_axis == 0 ? 1.0f : 0.0f, m_modal_axis == 1 ? 1.0f : 0.0f,
                    m_modal_axis == 2 ? 1.0f : 0.0f};
    f32 cx = 0, cy = 0;
    if (!viewport_projector(e, e.view.rect_w, e.view.rect_h).project(m_modal_pivot, &cx, &cy)) {
        return;
    }
    Vec3 move{};
    Affine turn;
    f32 factor = 1;
    if (m_modal == kModalMove) {
        if (!std::isnan(number)) {
            move = (m_modal_axis < 0 ? Vec3{1, 0, 0} : axis) * number;
        } else {
            Vec3 n = fwd;
            if (m_modal_axis >= 0) {
                const Vec3 c = render::cross(axis, render::cross(fwd, axis));
                n = render::length(c) > 1e-4f ? render::normalize(c) : fwd;
            }
            Vec3 p0, p1;
            if (!ray_plane(e, m_modal_x0, m_modal_y0, m_modal_pivot, n, &p0) ||
                !ray_plane(e, x, y, m_modal_pivot, n, &p1)) {
                return;
            }
            move = p1 - p0;
            if (m_modal_axis >= 0) {
                move = axis * render::dot(move, axis);
            }
            const f32 step = ev.ctrl ? 1.0f : 0.1f;
            move = {std::round(move.x / step) * step, std::round(move.y / step) * step,
                    std::round(move.z / step) * step};
        }
        m_modal_text = std::format("{:.1f}, {:.1f}, {:.1f}", move.x, move.y, move.z);
    } else if (m_modal == kModalRotate) {
        f32 deg = number;
        const Vec3 n = m_modal_axis >= 0 ? axis : fwd * -1.0f; // free: about the line of sight
        if (std::isnan(number)) {
            const f32 a0 = std::atan2(cy - m_modal_y0, m_modal_x0 - cx), a1 = std::atan2(cy - y, x - cx);
            const f32 step = ev.ctrl ? 15.0f : 1.0f;
            deg = std::remainder((a1 - a0) * 180.0f / 3.14159265f, 360.0f);
            deg = std::round(deg / step) * step * (render::dot(n, fwd) > 0 ? -1.0f : 1.0f);
        }
        turn = axis_turn(n, deg);
        m_modal_text = std::format("{:.0f}°", deg);
    } else {
        const f32 d0 = std::hypot(m_modal_x0 - cx, m_modal_y0 - cy), d1 = std::hypot(x - cx, y - cy);
        const f32 step = ev.ctrl ? 0.25f : 0.01f;
        factor = !std::isnan(number) ? number : std::round(d1 / std::max(d0, 1.0f) / step) * step;
        m_modal_text = std::format("{:.2f}", factor);
    }
    std::string bones;
    for (const PoseStart& s : m_pose_start) {
        BonePose p = s.pose;
        Channel ch = Channel::Location;
        if (m_modal == kModalMove) {
            const V3 local = model::inverse(s.parent).vector(from_vec(move));
            for (usize i = 0; i < 3; ++i) {
                p.location[i] += local[i];
            }
        } else if (m_modal == kModalRotate) {
            ch = Channel::Rotation;
            const Affine up = rotation_of(s.parent);
            p.rotation = model::rotation_angles(
                model::inverse(up) * turn * up * model::rotation_matrix(p.rotation), p.rotation);
        } else {
            ch = Channel::Scale;
            for (usize i = 0; i < 3; ++i) {
                if (m_modal_axis < 0 || static_cast<i32>(i) == m_modal_axis) {
                    p.scale[i] = std::clamp(p.scale[i] * factor, model::kMinPoseScale, model::kMaxPoseScale);
                }
            }
        }
        for (f32& v : p.channel(ch)) {
            v = std::round(v * 1000.0f) / 1000.0f; // readable numbers in the file
        }
        bones += std::format("{}{{\"bone\":{},\"{}\":{}}}", bones.empty() ? "" : ",", p.bone,
                             model::channel_name(ch), vec(p.channel(ch)));
    }
    if (bones != m_modal_sent) {
        m_modal_sent = bones;
        run(e, "model.pose.set", std::format("{{\"model\":{},\"bones\":[{}]}}", m_modal_doc, bones));
    }
}

void Editor::end_pose_modal(VfEngine& e, u8 kind, bool confirm) {
    m_modal_pose = false;
    model::Document* d = e.models.find(m_modal_doc);
    if (confirm && m_auto_key && !m_modal_sent.empty() && d == e.models.active()) {
        insert_keys(e, kind == kModalMove ? 1u : kind == kModalRotate ? 2u : 4u);
    }
    run(e, "model.history.end_group", std::format("{{\"model\":{}}}", d->id));
    if (!confirm && d->history.position() > m_modal_history) {
        run(e, "model.undo", std::format("{{\"model\":{}}}", d->id));
    }
}

// ---- mouse and overlay ----

// Shift+RMB puts the 3D cursor on the surface under the mouse, or on the plane through the old cursor.
void Editor::cursor_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    if (!ev.right_pressed || !ev.shift || !over_view || m_modal != kModalNone || !e.models.active()) {
        return;
    }
    const f32 x = ev.mouse_x - static_cast<f32>(e.view.rect_x),
              y = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    Vec3 o, dir, at;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &dir);
    const ViewportHit h = viewport_pick(e, o, dir);
    if (h.hit) {
        at = o + render::normalize(dir) * h.t;
    } else if (!ray_plane(e, x, y, to_vec(e.view.cursor), e.view.camera.forward(), &at)) {
        return;
    }
    auto half = [](f32 v) { return std::round(v * 2.0f) / 2.0f; }; // corners and centres of voxels
    run(e, "view.cursor", std::format("{{\"position\":[{},{},{}]}}", half(at.x), half(at.y), half(at.z)));
}

void Editor::pose_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    const model::Document* d = e.models.active();
    if (!d || !ev.left_pressed || !over_view || ev.alt) {
        return;
    }
    const f32 x = ev.mouse_x - static_cast<f32>(e.view.rect_x),
              y = ev.mouse_y - static_cast<f32>(e.view.rect_y);
    // The bone whose line is nearest to the click, otherwise the bone of the part under it.
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    std::vector<Affine> m;
    model::bone_matrices(d->model.rig, d->pose, &m);
    f32 best = 10.0f * ImGui::GetIO().DisplayFramebufferScale.x;
    u32 bone = 0;
    for (usize i = 0; i < m.size(); ++i) {
        const Bone& b = d->model.rig.bones[i];
        f32 ax, ay, bx, by;
        if (!proj.project(to_vec(m[i].point(b.head)), &ax, &ay) ||
            !proj.project(to_vec(m[i].point(b.tail)), &bx, &by)) {
            continue;
        }
        const f32 dx = bx - ax, dy = by - ay, len = dx * dx + dy * dy;
        const f32 t = len > 0 ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len, 0.0f, 1.0f) : 0.0f;
        const f32 dist = std::hypot(x - ax - t * dx, y - ay - t * dy);
        if (dist < best) {
            best = dist;
            bone = b.id;
        }
    }
    ViewportHit h;
    if (bone == 0 && pick_at(e, x, y, 0, &h) && h.part) {
        bone = model::part_bone(d->model, *h.part);
        if (d->active_part != h.part->id) {
            run(e, "model.part.set",
                std::format("{{\"model\":{},\"part\":{},\"active\":true}}", d->id, h.part->id));
        }
    }
    if (bone != 0 || !ev.shift) {
        select_bone(e, bone, ev.shift);
    }
}

void Editor::pose_overlay(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || e.view.rect_w == 0) {
        return;
    }
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    f32 x, y;
    if (const V3 c = e.view.cursor; (m_pose_mode || c != V3{}) && proj.project(to_vec(c), &x, &y)) {
        const ImVec2 p = to_screen(e, x, y);
        dl->AddCircle(p, 7, IM_COL32(255, 90, 80, 230), 0, 1.5f);
        dl->AddLine({p.x - 11, p.y}, {p.x + 11, p.y}, IM_COL32(255, 255, 255, 200));
        dl->AddLine({p.x, p.y - 11}, {p.x, p.y + 11}, IM_COL32(255, 255, 255, 200));
    }
    if (!m_pose_mode) {
        return;
    }
    const std::vector<u32> sel = selected_bones(e);
    std::vector<Affine> m;
    model::bone_matrices(d->model.rig, d->pose, &m);
    for (usize i = 0; i < m.size(); ++i) {
        const Bone& b = d->model.rig.bones[i];
        f32 tx, ty;
        if (!proj.project(to_vec(m[i].point(b.head)), &x, &y) ||
            !proj.project(to_vec(m[i].point(b.tail)), &tx, &ty)) {
            continue;
        }
        const bool selected = std::find(sel.begin(), sel.end(), b.id) != sel.end();
        const bool active = selected && sel.back() == b.id;
        const ImU32 line = active     ? IM_COL32(255, 200, 90, 255)
                           : selected ? IM_COL32(235, 130, 40, 255)
                                      : IM_COL32(190, 220, 255, 220);
        const ImVec2 h = to_screen(e, x, y), t = to_screen(e, tx, ty);
        const f32 dx = t.x - h.x, dy = t.y - h.y, len = std::max(1.0f, std::hypot(dx, dy));
        const f32 w = std::clamp(len * 0.1f, 3.0f, 9.0f); // Blender's bone: widest near the joint
        const ImVec2 mid{h.x + dx * 0.15f, h.y + dy * 0.15f}, side{-dy / len * w, dx / len * w};
        const ImVec2 shape[4] = {h, {mid.x + side.x, mid.y + side.y}, t, {mid.x - side.x, mid.y - side.y}};
        dl->AddConvexPolyFilled(shape, 4, (line & 0x00FFFFFFu) | 0x50000000u);
        dl->AddPolyline(shape, 4, line, 1.5f, ImDrawFlags_Closed);
        dl->AddCircleFilled(h, 4, line);
        if (selected) {
            dl->AddText({h.x + 8, h.y - 6 - ImGui::GetFontSize()}, line, b.name.c_str());
        }
    }
}

// ---- panel ----

void Editor::bone_rows(VfEngine& e, const model::Rig& rig, u32 parent, u32 depth) {
    if (depth > 64) {
        return;
    }
    for (const Bone& b : rig.bones) {
        if (b.parent != parent) {
            continue;
        }
        const bool selected = m_bone_sel_doc == e.models.active()->id &&
                              std::find(m_bone_sel.begin(), m_bone_sel.end(), b.id) != m_bone_sel.end();
        const std::string label = std::string(depth * 2, ' ') + b.name + std::format("##bone{}", b.id);
        if (ImGui::Selectable(label.c_str(), selected)) {
            select_bone(e, b.id, ImGui::GetIO().KeyShift);
        }
        bone_rows(e, rig, b.id, depth + 1);
    }
}

void Editor::pose_panel(VfEngine& e) {
    model::Document* d = e.models.active();
    if (!d) {
        return;
    }
    const u32 doc = d->id;
    if (ImGui::Button(tr("Add Bone"))) {
        add_bone(e);
    }
    tip(tr("At the 3D cursor (Shift+RMB moves it), under the selected bone"), Action::AddBone);
    ImGui::SameLine();
    if (ImGui::Button(std::format("{}##bones", tr("Delete")).c_str())) {
        delete_bones(e);
    }
    tip(nullptr, Action::DeleteBone);
    if (ImGui::Button(tr("Cursor to Part"))) {
        run(e, "view.cursor", "{\"to\":\"part\"}");
    }
    tip(tr("The 3D cursor goes to the centre of the active part"), Action::None, "view.cursor");
    if (ImGui::BeginChild("##bones", {0, ImGui::GetTextLineHeightWithSpacing() * 8},
                          ImGuiChildFlags_Borders)) {
        if (d->model.rig.bones.empty()) {
            ImGui::TextWrapped("%s", tr("No bones yet. Put the 3D cursor on a joint and press Add Bone."));
        }
        bone_rows(e, d->model.rig, 0, 0);
    }
    ImGui::EndChild();
    ImGui::Checkbox(tr("Auto Key"), &m_auto_key);
    tip(tr("Moving a bone also writes a key on the current frame"));
    const u32 id = active_bone(e);
    const Bone* b = d->model.rig.find_bone(id);
    if (!b) {
        end_pose_drag(e);
        return;
    }
    ImGui::PushID(static_cast<int>(id));
    ImGui::SeparatorText(b->name.c_str());
    const BonePose pose = d->pose.get(id);
    static constexpr const char* kLabels[] = {"Location", "Rotation", "Scale##pose"};
    for (const Channel ch : kChannels) { // the pose: a drag is one undo step
        V3 v = pose.channel(ch);
        const bool scale = ch == Channel::Scale;
        const bool changed =
            ImGui::DragFloat3(tr(kLabels[static_cast<usize>(ch)]), v.data(),
                              scale                     ? 0.01f
                              : ch == Channel::Rotation ? 0.5f
                                                        : 0.05f,
                              scale ? model::kMinPoseScale : 0.0f, scale ? model::kMaxPoseScale : 0.0f,
                              "%.2f", scale ? ImGuiSliderFlags_AlwaysClamp : 0);
        if (ImGui::IsItemActivated() && m_pose_group == 0 &&
            run(e, "model.history.begin_group", std::format("{{\"model\":{},\"label\":\"pose\"}}", doc))) {
            m_pose_group = doc;
        }
        if (changed) {
            run(e, "model.pose.set",
                std::format("{{\"model\":{},\"bones\":[{{\"bone\":{},\"{}\":{}}}]}}", doc, id,
                            model::channel_name(ch), vec(v)));
        }
        if (ImGui::IsItemDeactivated()) {
            if (ImGui::IsItemDeactivatedAfterEdit() && m_auto_key) {
                insert_keys(e, 1u << static_cast<u32>(ch));
            }
            end_pose_drag(e);
        }
    }
    if (ImGui::Button(tr("Insert Key"))) {
        insert_keys(e, 7);
    }
    tip(tr("Location, rotation and scale of the selected bones on the current frame"), Action::InsertKey,
        "model.key.set");
    ImGui::SameLine();
    if (ImGui::Button(tr("Reset Pose"))) {
        reset_pose(e);
    }
    tip(tr("The selected bones (or all) go back to rest"), Action::ResetPose, "model.pose.reset");
    ImGui::SameLine();
    if (ImGui::Button(tr("Mirror Pose"))) {
        mirror_pose(e);
    }
    tip(tr("The selected bones take the mirrored pose of the other side (arm.L and arm.R)"),
        Action::MirrorPose, "model.pose.mirror");

    b = d->model.rig.find_bone(id);
    ImGui::SeparatorText(tr("Bone at Rest"));
    char name[128];
    std::snprintf(name, sizeof(name), "%s", b->name.c_str());
    if (ImGui::InputText(tr("Name"), name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) && name[0] &&
        b->name != name) {
        run(e, "model.bone.set",
            std::format("{{\"model\":{},\"bone\":{},\"name\":{}}}", doc, id, jstr(name)));
    }
    b = d->model.rig.find_bone(id);
    const Bone* up = d->model.rig.find_bone(b->parent);
    if (ImGui::BeginCombo(tr("Parent"), up ? up->name.c_str() : tr("(none)"))) {
        u32 choice = b->parent;
        if (ImGui::Selectable(tr("(none)"), choice == 0)) {
            choice = 0;
        }
        for (const Bone& o : d->model.rig.bones) {
            if (!d->model.rig.below(o.id, id) && ImGui::Selectable(o.name.c_str(), choice == o.id)) {
                choice = o.id;
            }
        }
        if (choice != b->parent) {
            run(e, "model.bone.set",
                std::format("{{\"model\":{},\"bone\":{},\"parent\":{}}}", doc, id, choice));
        }
        ImGui::EndCombo();
    }
    b = d->model.rig.find_bone(id);
    for (const bool tail : {false, true}) { // committed when the drag ends
        V3& edit = tail ? m_bone_tail : m_bone_head;
        bool& dragging = tail ? m_bone_tail_drag : m_bone_head_drag;
        if (!dragging) {
            edit = tail ? b->tail : b->head;
        }
        ImGui::DragFloat3(tr(tail ? "Tail" : "Joint"), edit.data(), 0.05f, 0, 0, "%.1f");
        dragging = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            run(e, "model.bone.set",
                std::format("{{\"model\":{},\"bone\":{},\"{}\":{}}}", doc, id, tail ? "tail" : "head",
                            vec(edit)));
            b = d->model.rig.find_bone(id);
        }
    }
    if (ImGui::Button(tr("Joint to Cursor"))) {
        run(e, "model.bone.set",
            std::format("{{\"model\":{},\"bone\":{},\"head\":{}}}", doc, id, vec(e.view.cursor)));
    }
    tip(nullptr, Action::None, "model.bone.set");
    // The parts that follow the bone: tick them.
    if (ImGui::TreeNodeEx(tr("Parts of the Bone"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (usize i = 0; i < d->model.parts.size(); ++i) {
            const model::Part& p = d->model.parts[i];
            bool on = p.bone == id;
            if (ImGui::Checkbox(std::format("{}##bind{}", p.name, p.id).c_str(), &on)) {
                run(e, "model.part.set",
                    std::format("{{\"model\":{},\"part\":{},\"bone\":{}}}", doc, p.id, on ? id : 0));
            }
            const Bone* other = p.bone != id ? d->model.rig.find_bone(p.bone) : nullptr;
            if (other) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", other->name.c_str());
            }
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

} // namespace vf::editor
