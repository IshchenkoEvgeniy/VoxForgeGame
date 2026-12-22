// The Sculpt tool (phase 3 E3.2): dabs of model.sculpt along the cursor, one history group per
// stroke. The cursor and the surface normal follow the part as it was when the stroke began, so a
// stroke does not climb onto the bump it is making (Blender's strokes without "Accumulate").
#include "model/sculpt.h"

#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "model/session.h"
#include "voxel/raycast.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>

namespace vf::editor {
namespace {

using model::SculptBrush;
using render::Vec3;

struct BrushInfo {
    const char* name; // English, translated with tr()
    const char* hint;
};
// Indexed by SculptBrush.
constexpr BrushInfo kBrushes[] = {
    {"Draw", "Raises the surface"},
    {"Clay", "Adds a flat layer and fills dents"},
    {"Smooth##sculpt", "Rounds off edges and bumps"},
    {"Flatten", "Levels to the mean height"},
    {"Inflate", "Grows in all directions"},
    {"Grab", "Drag: pulls the surface after the cursor"},
    {"Pinch", "Draws towards the centre of the brush"},
    {"Crease", "Cuts a sharp groove"},
};
static_assert(std::size(kBrushes) == static_cast<usize>(SculptBrush::Count));

std::string vec3(IVec3 v) {
    return std::format("[{},{},{}]", v.x, v.y, v.z);
}

i32& comp(IVec3& v, i32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

f32 distance(IVec3 a, IVec3 b) {
    const f32 x = static_cast<f32>(a.x - b.x), y = static_cast<f32>(a.y - b.y),
              z = static_cast<f32>(a.z - b.z);
    return std::sqrt(x * x + y * y + z * z);
}

} // namespace

void Editor::sculpt_panel(f32 width) {
    ImGui::TextUnformatted(tr("Brush"));
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("##sculpt_brush", tr(kBrushes[m_sculpt_brush].name))) {
        for (u32 i = 0; i < std::size(kBrushes); ++i) {
            if (ImGui::Selectable(tr(kBrushes[i].name), m_sculpt_brush == i)) {
                m_sculpt_brush = static_cast<u8>(i);
            }
            tip(tr(kBrushes[i].hint), Action::None, "model.sculpt");
        }
        ImGui::EndCombo();
    }
    tip(tr(kBrushes[m_sculpt_brush].hint), Action::None, "model.sculpt");
    ImGui::TextUnformatted(tr("Radius"));
    ImGui::SetNextItemWidth(width);
    ImGui::SliderInt("##sculpt_radius", &m_sculpt_radius, 1, static_cast<int>(model::kMaxSculptRadius), "%d",
                     ImGuiSliderFlags_AlwaysClamp);
    if (static_cast<SculptBrush>(m_sculpt_brush) != SculptBrush::Grab) {
        ImGui::TextUnformatted(tr("Strength"));
        ImGui::SetNextItemWidth(width);
        ImGui::SliderFloat("##sculpt_strength", &m_sculpt_strength, 0.1f, model::kMaxSculptStrength, "%.1f",
                           ImGuiSliderFlags_AlwaysClamp);
        tip(tr("Voxels per dab in the centre of the brush; a pen presses softer"), Action::None);
    }
    ImGui::Checkbox(tr("Paint with the current colour"), &m_sculpt_color);
    tip(tr("Off: added voxels take the colour of the surface"), Action::None);
}

// The voxel of the stroke's original surface under the cursor (part coordinates).
bool Editor::sculpt_pick(const VfEngine& e, f32 x, f32 y, IVec3* out) const {
    Vec3 o, dir;
    viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &dir);
    const f32 origin[3] = {o.x - static_cast<f32>(m_sculpt_offset.x),
                           o.y - static_cast<f32>(m_sculpt_offset.y),
                           o.z - static_cast<f32>(m_sculpt_offset.z)};
    const f32 d[3] = {dir.x, dir.y, dir.z};
    const IBox clip{e.view.clip_box.min - m_sculpt_offset, e.view.clip_box.max - m_sculpt_offset};
    voxel::RayHit hit;
    if (!voxel::raycast(m_sculpt_before, origin, d, 1e7f, e.view.clip ? &clip : nullptr, &hit)) {
        return false;
    }
    *out = hit.voxel;
    return true;
}

// Sends the dabs `points` (part coordinates), mirrored by the symmetry planes of the model.
void Editor::sculpt_send(VfEngine& e, const std::vector<IVec3>& points) {
    const SculptBrush brush = static_cast<SculptBrush>(m_sculpting_brush);
    f32 normal[3] = {};
    const bool directed =
        brush != SculptBrush::Smooth && brush != SculptBrush::Inflate && brush != SculptBrush::Grab &&
        model::sculpt_normal(m_sculpt_before, points.back(), static_cast<f32>(m_sculpt_radius), normal);
    const f32 strength =
        brush == SculptBrush::Smooth && m_sculpt_shift
            ? 1.0f
            : std::clamp(m_sculpt_strength * m_sculpt_pressure, 0.05f, model::kMaxSculptStrength);
    for (u32 mirror = 0; mirror < 8; ++mirror) {
        bool skip = false;
        for (u32 axis = 0; axis < 3; ++axis) {
            skip |= ((mirror >> axis) & 1u) != 0 && !m_symmetry[axis];
        }
        if (skip) {
            continue;
        }
        std::string list;
        for (IVec3 p : points) {
            for (i32 axis = 0; axis < 3; ++axis) {
                if ((mirror >> axis) & 1u) { // the plane between model voxels -1 and 0
                    comp(p, axis) = -1 - comp(p, axis) - 2 * comp(m_sculpt_offset, axis);
                }
            }
            list += (list.empty() ? "" : ",") + vec3(p);
        }
        std::string params =
            std::format("{{\"model\":{},\"part\":{},\"brush\":\"{}\",\"points\":[{}],\"radius\":{}",
                        m_stroke_doc, m_stroke_part, model::sculpt_brush_name(brush), list, m_sculpt_radius);
        if (brush != SculptBrush::Grab) {
            params += std::format(",\"strength\":{:.3f},\"first_dab\":{}",
                                  m_sculpt_invert ? -strength : strength, m_sculpt_dab);
        }
        if (directed) {
            params +=
                std::format(",\"normal\":[{:.4f},{:.4f},{:.4f}]", (mirror & 1u) ? -normal[0] : normal[0],
                            (mirror & 2u) ? -normal[1] : normal[1], (mirror & 4u) ? -normal[2] : normal[2]);
        }
        if (m_sculpt_color) {
            params += std::format(",\"color\":{}", m_color);
        }
        if (!run(e, "model.sculpt", params + "}")) {
            finish_stroke(e); // a locked part: one message, not one per dab
            return;
        }
    }
    m_sculpt_dab += static_cast<u32>(points.size());
}

void Editor::sculpt_press(VfEngine& e, const platform::WindowEvents& ev, f32 x, f32 y) {
    const model::Document* d = e.models.active();
    const model::Part* part = d ? d->model.find_part(d->active_part) : nullptr;
    if (!part) {
        notify(tr("Select a part in the outliner first"), true);
        return;
    }
    m_sculpt_before = part->volume;
    m_sculpt_before.attach_journal(nullptr);
    m_sculpt_before.track_changes(false);
    m_sculpt_offset = part->offset;
    IVec3 p;
    if (!sculpt_pick(e, x, y, &p) ||
        !run(e, "model.history.begin_group",
             std::format("{{\"model\":{},\"label\":\"model.sculpt\"}}", d->id))) {
        m_sculpt_before.clear();
        return;
    }
    m_stroke = m_sculpting = true;
    m_stroke_doc = d->id;
    m_stroke_part = part->id;
    m_stroke_last = p;
    m_sculpt_target = p;
    m_sculpt_dab = 0;
    m_sculpt_shift = ev.shift;
    m_sculpt_invert = ev.ctrl && !ev.shift;
    m_sculpt_pressure = ev.pressure;
    m_sculpting_brush = ev.shift ? static_cast<u8>(SculptBrush::Smooth) : m_sculpt_brush;
    if (static_cast<SculptBrush>(m_sculpting_brush) != SculptBrush::Grab) {
        sculpt_send(e, {p});
    }
}

void Editor::sculpt_move(VfEngine& e, const platform::WindowEvents& ev, f32 x, f32 y) {
    const model::Document* d = e.models.find(m_stroke_doc);
    if (!d || !d->model.find_part(m_stroke_part)) {
        finish_stroke(e);
        return;
    }
    const bool grab = static_cast<SculptBrush>(m_sculpting_brush) == SculptBrush::Grab;
    if (grab) { // the target moves in the plane through the start that faces the camera
        Vec3 o, dir, co, forward;
        viewport_ray(e, x, y, e.view.rect_w, e.view.rect_h, &o, &dir);
        viewport_ray(e, static_cast<f32>(e.view.rect_w) * 0.5f, static_cast<f32>(e.view.rect_h) * 0.5f,
                     e.view.rect_w, e.view.rect_h, &co, &forward);
        const IVec3 s = m_stroke_last + m_sculpt_offset;
        const Vec3 start{static_cast<f32>(s.x) + 0.5f, static_cast<f32>(s.y) + 0.5f,
                         static_cast<f32>(s.z) + 0.5f};
        const Vec3 rel = start - o;
        const f32 dn = dir.x * forward.x + dir.y * forward.y + dir.z * forward.z;
        if (dn > 1e-4f) {
            const f32 t = (rel.x * forward.x + rel.y * forward.y + rel.z * forward.z) / dn;
            const Vec3 q = o + dir * t;
            m_sculpt_target = IVec3{static_cast<i32>(std::floor(q.x)), static_cast<i32>(std::floor(q.y)),
                                    static_cast<i32>(std::floor(q.z))} -
                              m_sculpt_offset;
        }
    }
    if (!ev.left) {
        if (grab && !(m_sculpt_target == m_stroke_last)) {
            sculpt_send(e, {m_stroke_last, m_sculpt_target});
        }
        finish_stroke(e);
        return;
    }
    IVec3 p;
    const f32 spacing = std::max(1.0f, static_cast<f32>(m_sculpt_radius) * 0.5f);
    if (grab || !sculpt_pick(e, x, y, &p) || distance(p, m_stroke_last) < spacing) {
        return;
    }
    m_sculpt_pressure = ev.pressure;
    // A fast cursor jumps: fill the gap, without repeating the dab already made at its start.
    const IVec3 ends[2] = {m_stroke_last, p};
    std::vector<IVec3> dabs;
    model::sculpt_dabs(ends, 2, static_cast<f32>(m_sculpt_radius), &dabs);
    dabs.erase(dabs.begin());
    m_stroke_last = p;
    sculpt_send(e, dabs);
}

} // namespace vf::editor
