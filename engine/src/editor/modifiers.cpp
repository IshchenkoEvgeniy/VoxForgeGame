// Modifier stack of the active part in the Properties panel (E3.1, ADR-046). The controls are built
// from the table of modifier types (model/modifiers.h); every change is a model.modifier.* command.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "model/evaluate.h"

#include <format>
#include <imgui.h>

namespace vf::editor {
namespace {

using model::Modifier;
using model::ModifierType;
using model::ParamDesc;
using model::ParamKind;
using model::ParamValue;

std::string param_json(const ParamDesc& d, const ParamValue& v) {
    if (d.kind == ParamKind::Choice) {
        return jstr(model::choice_name(d, static_cast<i32>(v.v[0])));
    }
    const auto number = [&](u32 c) {
        return d.integral() ? std::format("{}", static_cast<i64>(v.v[c])) : std::format("{}", v.v[c]);
    };
    return d.components() == 1 ? number(0) : std::format("[{},{},{}]", number(0), number(1), number(2));
}

} // namespace

// Edits one value. True when a finished change should be sent (a drag sends once, at its end).
bool Editor::modifier_param(const model::Model& m, const model::Part& part, const ParamDesc& d,
                            ParamValue* v) {
    const char* label = tr(d.name);
    const std::string id = std::format("{}##{}", label, d.name);
    bool done = false;
    switch (d.kind) {
    case ParamKind::Choice: {
        const i32 now = static_cast<i32>(v->v[0]);
        const std::string shown(model::choice_name(d, now));
        if (ImGui::BeginCombo(id.c_str(), tr(shown.c_str()))) {
            for (i32 i = 0; i <= static_cast<i32>(d.hi); ++i) {
                const std::string name(model::choice_name(d, i));
                if (ImGui::Selectable(tr(name.c_str()), i == now) && i != now) {
                    v->v[0] = i;
                    done = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case ParamKind::Part: {
        const model::Part* now = m.find_part(static_cast<u32>(v->v[0]));
        if (ImGui::BeginCombo(id.c_str(), now ? now->name.c_str() : tr("(none)"))) {
            for (const model::Part& p : m.parts) {
                if (model::operand_allowed(m, part.id, p.id) &&
                    ImGui::Selectable(p.name.c_str(), now && now->id == p.id) && !(now && now->id == p.id)) {
                    v->v[0] = p.id;
                    done = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case ParamKind::Color: {
        const u32 c = static_cast<u32>(v->v[0]);
        if (c != 0 && c < m.palette.size()) {
            const model::PaletteEntry& e = m.palette[c];
            ImGui::ColorButton("##colour", ImVec4(e.r / 255.0f, e.g / 255.0f, e.b / 255.0f, 1.0f));
            ImGui::SameLine();
        }
        if (ImGui::Button(tr("Use current colour")) && m_color != c) {
            v->v[0] = m_color;
            done = true;
        }
        if (d.lo == 0 && c != 0) {
            ImGui::SameLine();
            if (ImGui::Button(tr("Reset"))) {
                v->v[0] = 0;
                done = true;
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
        break;
    }
    case ParamKind::Int:
    case ParamKind::IntVec: {
        int x[3] = {static_cast<int>(v->v[0]), static_cast<int>(v->v[1]), static_cast<int>(v->v[2])};
        if (ImGui::DragScalarN(id.c_str(), ImGuiDataType_S32, x, static_cast<int>(d.components()), 0.1f)) {
            for (u32 c = 0; c < d.components(); ++c) {
                v->v[c] = std::clamp(static_cast<f64>(x[c]), d.lo, d.hi);
            }
        }
        done = ImGui::IsItemDeactivatedAfterEdit();
        break;
    }
    case ParamKind::Number:
    case ParamKind::NumVec: {
        const f32 speed = d.hi <= 10 ? 0.01f : 0.5f; // halves: planes and centres of voxels
        const f64 lo = d.lo, hi = d.hi;
        ImGui::DragScalarN(id.c_str(), ImGuiDataType_Double, v->v, static_cast<int>(d.components()), speed,
                           &lo, &hi, d.hi <= 10 ? "%.2f" : "%.1f", ImGuiSliderFlags_AlwaysClamp);
        done = ImGui::IsItemDeactivatedAfterEdit();
        break;
    }
    }
    tip(tr(d.doc));
    return done;
}

void Editor::modifiers_panel(VfEngine& e, u32 doc, u32 part_id) {
    const model::Document* d = e.models.find(doc);
    const model::Part* part = d ? d->model.find_part(part_id) : nullptr;
    if (!part || !ImGui::CollapsingHeader(tr("Modifiers"), ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    // One command at most per frame, run after the list is drawn: it changes what the list shows.
    std::string command, params;
    const std::string target = std::format("\"model\":{},\"part\":{}", doc, part_id);
    ImGui::PushID("modifiers");
    ImGui::BeginDisabled(part->locked);
    if (ImGui::Button(tr("Add Modifier"))) {
        ImGui::OpenPopup("##add_modifier");
    }
    if (ImGui::BeginPopup("##add_modifier")) {
        for (u8 t = 0; t < static_cast<u8>(ModifierType::Count); ++t) {
            const ModifierType type = static_cast<ModifierType>(t);
            const model::ModifierInfo& info = model::modifier_info(type);
            // Starting values that make sense for this part.
            std::string start;
            bool possible = true;
            if (type == ModifierType::Boolean) {
                possible = false;
                for (const model::Part& p : d->model.parts) {
                    if (!possible && model::operand_allowed(d->model, part_id, p.id)) {
                        possible = true;
                        start = std::format("\"part\":{}", p.id);
                    }
                }
            } else if (type == ModifierType::Recolor) {
                possible = m_color != 0;
                start = std::format("\"to\":{}", m_color);
            }
            if (ImGui::MenuItem(tr(info.name), nullptr, false, possible)) {
                if (type == ModifierType::Array) { // side by side
                    start = std::format("\"step\":[{},0,0]", std::max(1, part->shown().bounds().size().x));
                }
                command = "model.modifier.add";
                params = std::format("{{{},\"type\":\"{}\",\"params\":{{{}}}}}", target, info.name, start);
            }
            tip(tr(info.doc), Action::None, "model.modifier.add");
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!part->modified());
    if (ImGui::Button(tr("Apply All"))) {
        command = "model.modifier.apply";
        params = std::format("{{{}}}", target);
    }
    tip(tr("Bake the result into the voxels of the part and remove the modifiers"), Action::None,
        "model.modifier.apply");
    ImGui::EndDisabled();
    if (part->modified()) {
        ImGui::TextDisabled("%s", tr("Tools change the source voxels"));
    }

    for (usize i = 0; i < part->modifiers.size(); ++i) {
        const Modifier& m = part->modifiers[i];
        const model::ModifierInfo& info = model::modifier_info(m.type);
        const std::string self = std::format("{},\"modifier\":{}", target, m.id);
        ImGui::PushID(static_cast<int>(m.id));
        ImGui::Separator();
        const f32 right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        bool enabled = m.enabled;
        if (ImGui::Checkbox("##enabled", &enabled)) {
            command = "model.modifier.set";
            params = std::format("{{{},\"enabled\":{}}}", self, enabled);
        }
        ImGui::SameLine();
        const bool open = ImGui::TreeNodeEx(
            "##body", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap, "%s", tr(info.name));
        tip(tr(info.doc));
        const f32 button = ImGui::GetFrameHeight();
        const f32 gap = ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine(right - 3 * button - 2 * gap);
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
            command = "model.modifier.set";
            params = std::format("{{{},\"index\":{}}}", self, i - 1);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == part->modifiers.size());
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
            command = "model.modifier.set";
            params = std::format("{{{},\"index\":{}}}", self, i + 1);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("X", ImVec2(button, button))) {
            command = "model.modifier.remove";
            params = std::format("{{{}}}", self);
        }
        tip(tr("Remove the modifier"), Action::None, "model.modifier.remove");
        if (const std::string* error = m.enabled ? model::modifier_error(*part, m.id) : nullptr) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
            ImGui::TextWrapped("%s: %s", tr("Skipped"), error->c_str());
            ImGui::PopStyleColor();
        }
        if (open) {
            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
            for (usize k = 0; k < info.params.size(); ++k) {
                ImGui::PushID(static_cast<int>(k));
                // The value being dragged lives in the panel until the drag ends.
                const bool mine = m_mod_drag && m_mod_doc == doc && m_mod_part == part_id &&
                                  m_mod_id == m.id && m_mod_param == k;
                ParamValue v = mine ? m_mod_value : m.values[k];
                const bool done = modifier_param(d->model, *part, info.params[k], &v);
                if (ImGui::IsItemActive()) {
                    m_mod_drag = true;
                    m_mod_doc = doc;
                    m_mod_part = part_id;
                    m_mod_id = m.id;
                    m_mod_param = k;
                    m_mod_value = v;
                } else if (mine) {
                    m_mod_drag = false;
                }
                if (done && !(v == m.values[k])) {
                    command = "model.modifier.set";
                    params = std::format("{{{},\"params\":{{\"{}\":{}}}}}", self, info.params[k].name,
                                         param_json(info.params[k], v));
                }
                ImGui::PopID();
            }
            ImGui::PopItemWidth();
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    if (!command.empty()) {
        run(e, command, params);
    }
}

} // namespace vf::editor
