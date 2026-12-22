// Panels of the editor: outliner, properties, palette, history. They read the model directly and
// change it only through commands (Editor::run, source "user").
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"

#include <cstdio>
#include <cstring>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>

namespace vf::editor {
namespace {

// A docked panel: the tab closes it (View menu brings it back); no extra close and menu buttons.
bool begin_panel(const std::string& title, bool* open) {
    ImGuiWindowClass wc;
    wc.DockNodeFlagsOverrideSet = static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_NoWindowMenuButton) |
                                  ImGuiDockNodeFlags_NoCloseButton;
    ImGui::SetNextWindowClass(&wc);
    return ImGui::Begin(title.c_str(), open);
}

ImVec4 to_imvec(const model::PaletteEntry& c) {
    return ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
}

std::string hex(const f32 rgb[3]) {
    auto b = [](f32 v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return std::format("#{:02x}{:02x}{:02x}", b(rgb[0]), b(rgb[1]), b(rgb[2]));
}

// A part name not used yet: "part", "part_2", ...
std::string free_part_name(const model::Model& m) {
    for (u32 n = 1;; ++n) {
        const std::string name = n == 1 ? std::string("part") : std::format("part_{}", n);
        bool used = false;
        for (const model::Part& p : m.parts) {
            used |= p.name == name;
        }
        if (!used) {
            return name;
        }
    }
}

// Who made a history step, for people: "user" -> "you", "ai:claude" -> "AI claude".
std::string source_label(const Editor& ed, std::string_view source) {
    if (source == "user") {
        return ed.tr("you");
    }
    if (source.starts_with("ai:")) {
        return std::format("{} {}", ed.tr("AI"), source.substr(3));
    }
    if (source == "recipe" || source == "game") {
        return ed.tr(source == "recipe" ? "recipe" : "game");
    }
    return source == "rpc" ? std::string("RPC") : std::string(source);
}

} // namespace

// ---- outliner: open models as tabs, the part tree of the active one ----

void Editor::outliner(VfEngine& e) {
    if (!begin_panel(m_title_outliner, &m_show_outliner)) {
        ImGui::End();
        return;
    }
    const u32 active = e.models.active_id();
    u32 close_doc = 0;
    if (ImGui::BeginTabBar("##models",
                           ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (const auto& doc : e.models.documents()) {
            bool open = true;
            ImGuiTabItemFlags flags = doc->dirty ? ImGuiTabItemFlags_UnsavedDocument : 0;
            if (doc->id == active && m_shown_doc != active) {
                flags |= ImGuiTabItemFlags_SetSelected; // activated elsewhere (menu, RPC)
            }
            const std::string label = std::format("{}###doc{}", doc->model.name, doc->id);
            if (ImGui::BeginTabItem(label.c_str(), &open, flags)) {
                if (doc->id != active && m_shown_doc == active) {
                    run(e, "model.activate", std::format("{{\"model\":{}}}", doc->id));
                }
                ImGui::EndTabItem();
            }
            if (!open) {
                close_doc = doc->id;
            }
        }
        ImGui::EndTabBar();
    }
    m_shown_doc = e.models.active_id();
    if (close_doc != 0) {
        close_model(e, close_doc);
    }

    model::Document* d = e.models.active();
    if (!d) {
        ImGui::TextDisabled("%s", tr("No model open"));
        if (ImGui::Button(tr("New Model"))) {
            new_model(e);
        }
        ImGui::End();
        return;
    }
    if (boxes_active(e)) { // its parts are the sides of the boxes
        box_list(e);
        ImGui::End();
        return;
    }
    const ImGuiTableFlags tf =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY;
    const f32 footer = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginTable("##parts", 3, tf, ImVec2(0, -footer))) {
        ImGui::TableSetupColumn(tr("Part"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Visible"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Locked"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        part_rows(e, d->id, 0, 0);
        ImGui::EndTable();
    }
    if (ImGui::Button(tr("+ Part"))) {
        run(e, "model.part.add",
            std::format("{{\"model\":{},\"name\":{}}}", d->id, jstr(free_part_name(d->model))));
    }
    ImGui::SameLine();
    const model::Part* ap = d->model.find_part(d->active_part);
    ImGui::BeginDisabled(!ap || d->model.parts.size() <= 1);
    if (ImGui::Button(tr("Delete Part")) && ap) {
        run(e, "model.part.remove", std::format("{{\"model\":{},\"part\":{}}}", d->id, ap->id));
    }
    ImGui::EndDisabled();
    ImGui::End();
}

void Editor::part_rows(VfEngine& e, u32 doc_id, u32 parent, int depth) {
    model::Document* d = e.models.find(doc_id);
    if (!d || depth > 64) {
        return;
    }
    // Copy the ids first: a command below may change the part list.
    std::vector<u32> ids;
    for (const model::Part& p : d->model.parts) {
        if (p.parent == parent) {
            ids.push_back(p.id);
        }
    }
    for (const u32 id : ids) {
        d = e.models.find(doc_id);
        const model::Part* p = d ? d->model.find_part(id) : nullptr;
        if (!p) {
            continue;
        }
        ImGui::PushID(static_cast<int>(id));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Indent(static_cast<f32>(depth) * ImGui::GetStyle().IndentSpacing);
        if (m_rename_part == id) {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) {
                ImGui::SetKeyboardFocusHere();
            }
            const bool done =
                ImGui::InputText("##rename", m_rename_buf, sizeof(m_rename_buf),
                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if (done) {
                if (std::strlen(m_rename_buf) > 0 && p->name != m_rename_buf) {
                    run(e, "model.part.set",
                        std::format("{{\"model\":{},\"part\":{},\"name\":{}}}", doc_id, id,
                                    jstr(m_rename_buf)));
                }
                m_rename_part = 0;
            } else if (ImGui::IsItemDeactivated()) {
                m_rename_part = 0; // Esc or click elsewhere
            }
        } else {
            const bool is_active = d->active_part == id;
            if (ImGui::Selectable(p->name.c_str(), is_active,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap |
                                      ImGuiSelectableFlags_AllowDoubleClick)) {
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    m_rename_part = id;
                    std::snprintf(m_rename_buf, sizeof(m_rename_buf), "%s", p->name.c_str());
                } else if (!is_active) {
                    run(e, "model.part.set",
                        std::format("{{\"model\":{},\"part\":{},\"active\":true}}", doc_id, id));
                }
            }
            if (ImGui::BeginPopupContextItem("##part_menu")) {
                if (ImGui::MenuItem(tr("Rename"))) {
                    m_rename_part = id;
                    std::snprintf(m_rename_buf, sizeof(m_rename_buf), "%s", p->name.c_str());
                }
                if (ImGui::MenuItem(tr("Add Child Part"))) {
                    run(e, "model.part.add",
                        std::format("{{\"model\":{},\"name\":{},\"parent\":{}}}", doc_id,
                                    jstr(free_part_name(d->model)), id));
                }
                if (ImGui::MenuItem(tr("Delete"), nullptr, false, d->model.parts.size() > 1)) {
                    run(e, "model.part.remove", std::format("{{\"model\":{},\"part\":{}}}", doc_id, id));
                }
                ImGui::EndPopup();
            }
        }
        ImGui::Unindent(static_cast<f32>(depth) * ImGui::GetStyle().IndentSpacing);
        d = e.models.find(doc_id);
        p = d ? d->model.find_part(id) : nullptr;
        if (p) {
            ImGui::TableNextColumn();
            bool visible = p->visible;
            if (ImGui::Checkbox("##visible", &visible)) {
                run(e, "model.part.set",
                    std::format("{{\"model\":{},\"part\":{},\"visible\":{}}}", doc_id, id, visible));
            }
            ImGui::TableNextColumn();
            bool locked = p->locked;
            if (ImGui::Checkbox("##locked", &locked)) {
                run(e, "model.part.set",
                    std::format("{{\"model\":{},\"part\":{},\"locked\":{}}}", doc_id, id, locked));
            }
            part_rows(e, doc_id, id, depth + 1);
        }
        ImGui::PopID();
    }
}

// ---- properties: the model and its active part ----

void Editor::properties(VfEngine& e) {
    if (!begin_panel(m_title_properties, &m_show_properties)) {
        ImGui::End();
        return;
    }
    model::Document* d = e.models.active();
    if (!d) {
        ImGui::TextDisabled("%s", tr("No model open"));
        ImGui::End();
        return;
    }
    if (stand_active(e)) {
        stand_properties(e);
        ImGui::End();
        return;
    }
    if (boxes_active(e)) {
        box_properties(e);
        ImGui::End();
        return;
    }
    if (ImGui::CollapsingHeader(tr("Model"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const IBox b = d->model.bounds();
        if (ImGui::BeginTable("##model", 2)) {
            ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
            auto row = [](const char* k, const std::string& v) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", k);
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", v.c_str());
            };
            row(tr("Name"), d->model.name);
            row(tr("File"), d->path.empty() ? std::string(tr("not saved")) : d->path);
            row(tr("Voxels"), std::to_string(d->model.voxel_count()));
            row(tr("Size"), b.empty() ? std::string("-")
                                      : std::format("{} x {} x {}", b.max.x - b.min.x + 1,
                                                    b.max.y - b.min.y + 1, b.max.z - b.min.z + 1));
            row(tr("Voxel size"), std::format("{:g}", d->model.voxel_size));
            ImGui::EndTable();
        }
    }
    model::Part* p = d->model.find_part(d->active_part);
    if (p && ImGui::CollapsingHeader(tr("Active Part"), ImGuiTreeNodeFlags_DefaultOpen)) {
        const u32 doc = d->id, id = p->id;
        ImGui::PushID(static_cast<int>(id));
        char name[128];
        std::snprintf(name, sizeof(name), "%s", p->name.c_str());
        if (ImGui::InputText(tr("Name"), name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) &&
            std::strlen(name) > 0 && p->name != name) {
            run(e, "model.part.set",
                std::format("{{\"model\":{},\"part\":{},\"name\":{}}}", doc, id, jstr(name)));
        }
        // The offset is committed when the drag ends: one history step per change.
        static_assert(sizeof(IVec3) == 3 * sizeof(int), "IVec3 is three ints");
        // The panel keeps the dragged value until the drag ends; the model changes only by command.
        if (!m_offset_dragging || m_offset_part != id) {
            m_offset_edit = p->offset;
        }
        ImGui::DragInt3(tr("Offset"), &m_offset_edit.x, 0.1f);
        m_offset_dragging = ImGui::IsItemActive();
        m_offset_part = id;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            run(e, "model.part.set",
                std::format("{{\"model\":{},\"part\":{},\"offset\":[{},{},{}]}}", doc, id, m_offset_edit.x,
                            m_offset_edit.y, m_offset_edit.z));
        }
        // Parent: any part that is not this one or below it.
        d = e.models.find(doc);
        p = d ? d->model.find_part(id) : nullptr;
        if (p) {
            const model::Part* parent = d->model.find_part(p->parent);
            if (ImGui::BeginCombo(tr("Parent"), parent ? parent->name.c_str() : tr("(none)"))) {
                if (ImGui::Selectable(tr("(none)"), p->parent == 0) && p->parent != 0) {
                    run(e, "model.part.set",
                        std::format("{{\"model\":{},\"part\":{},\"parent\":0}}", doc, id));
                }
                for (const model::Part& q : d->model.parts) {
                    bool below = q.id == id;
                    for (u32 up = q.parent, guard = 0; up != 0 && !below && guard < 64; ++guard) {
                        below = up == id;
                        const model::Part* pp = d->model.find_part(up);
                        up = pp ? pp->parent : 0;
                    }
                    if (!below && ImGui::Selectable(q.name.c_str(), p->parent == q.id) && p->parent != q.id) {
                        run(e, "model.part.set",
                            std::format("{{\"model\":{},\"part\":{},\"parent\":{}}}", doc, id, q.id));
                        break;
                    }
                }
                ImGui::EndCombo();
            }
        }
        d = e.models.find(doc);
        p = d ? d->model.find_part(id) : nullptr;
        if (p) {
            ImGui::Text("%s: %llu", tr("Voxels"), static_cast<unsigned long long>(p->volume.count()));
            const model::Vec3 c = e.view.cursor;
            if (ImGui::Button(tr("Pivot to Cursor"))) {
                run(e, "model.part.set",
                    std::format("{{\"model\":{},\"part\":{},\"pivot\":[{},{},{}]}}", doc, id,
                                c[0] - static_cast<f32>(p->offset.x), c[1] - static_cast<f32>(p->offset.y),
                                c[2] - static_cast<f32>(p->offset.z)));
            }
            tip(tr("The part turns and scales about the 3D cursor (Shift+RMB)"), Action::None,
                "model.part.set");
            p = e.models.find(doc)->model.find_part(id);
            if (p && p->has_pivot) {
                ImGui::SameLine();
                if (ImGui::Button(tr("Clear Pivot"))) {
                    run(e, "model.part.set",
                        std::format("{{\"model\":{},\"part\":{},\"pivot\":null}}", doc, id));
                }
            }
        }
        ImGui::PopID();
        modifiers_panel(e, doc, id);
    }
    references_panel(e);
    ImGui::End();
}

void Editor::references_panel(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || d->model.references.empty() || !ImGui::CollapsingHeader(tr("Reference Pictures"))) {
        return;
    }
    const std::vector<model::Reference> list = d->model.references; // commands below change the model's
    for (const model::Reference& r : list) {
        ImGui::PushID(static_cast<int>(r.id));
        auto set = [&](const std::string& field) {
            run(e, "model.reference.set",
                std::format("{{\"model\":{},\"reference\":{},{}}}", d->id, r.id, field));
        };
        bool visible = r.visible;
        if (ImGui::Checkbox(r.name.c_str(), &visible)) {
            set(std::format("\"visible\":{}", visible));
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Delete"))) {
            run(e, "model.reference.remove", std::format("{{\"model\":{},\"reference\":{}}}", d->id, r.id));
        }
        // One value is dragged at a time: it is kept here until the drag ends.
        model::Reference& edit = m_ref_edit;
        const bool editing = m_ref_dragging && edit.id == r.id;
        model::Reference v = editing ? edit : r;
        bool active = false, done = false;
        std::string field;
        ImGui::DragFloat3(tr("Center"), v.center.data(), 0.1f, 0, 0, "%.1f");
        active |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            field = std::format("\"center\":[{},{},{}]", v.center[0], v.center[1], v.center[2]);
            done = true;
        }
        ImGui::DragFloat(tr("Width"), &v.width, 0.1f, 0.01f, 1e6f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        active |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            field = std::format("\"width\":{}", v.width);
            done = true;
        }
        ImGui::SliderFloat(tr("Opacity"), &v.opacity, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        active |= ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            field = std::format("\"opacity\":{}", v.opacity);
            done = true;
        }
        if (active) {
            m_ref_dragging = true;
            edit = v;
        } else if (editing) {
            m_ref_dragging = false;
        }
        if (done) {
            set(field);
        }
        ImGui::PopID();
    }
}

// ---- palette: the current colour for tools, colour editing ----

void Editor::palette(VfEngine& e) {
    if (!begin_panel(m_title_palette, &m_show_palette) ||
        stand_active(e)) { // its colours come from the families
        ImGui::End();
        return;
    }
    if (boxes_active(e)) { // the pictures of the box model
        box_textures(e);
        ImGui::End();
        return;
    }
    model::Document* d = e.models.active();
    if (!d) {
        ImGui::TextDisabled("%s", tr("No model open"));
        ImGui::End();
        return;
    }
    const std::vector<model::PaletteEntry>& pal = d->model.palette;
    if (m_color == 0 || m_color >= pal.size()) {
        m_color = pal.size() > 1 ? 1 : 0;
    }
    if (m_color != 0) {
        const model::PaletteEntry& c = pal[m_color];
        const f32 big = ImGui::GetFrameHeight() * 1.6f;
        ImGui::ColorButton("##current", to_imvec(c), ImGuiColorEditFlags_NoTooltip, ImVec2(big, big));
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::Text("%s %u", tr("Colour"), m_color);
        ImGui::TextDisabled("%s %s", model::format_hex_color(c).c_str(), c.name.c_str());
        ImGui::EndGroup();
        ImGui::Separator();
    }
    const f32 cell = ImGui::GetFrameHeight();
    const f32 spacing = ImGui::GetStyle().ItemSpacing.x * 0.5f;
    const int per_row =
        std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + spacing) / (cell + spacing)));
    bool open_editor = false;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing, spacing));
    for (u32 i = 1; i < pal.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if ((i - 1) % static_cast<u32>(per_row) != 0) {
            ImGui::SameLine();
        }
        const bool selected = i == m_color;
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 1));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        if (ImGui::ColorButton("##c", to_imvec(pal[i]), ImGuiColorEditFlags_NoTooltip, ImVec2(cell, cell))) {
            m_color = i;
        }
        if (selected) {
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%u  %s  %s", i, model::format_hex_color(pal[i]).c_str(), pal[i].name.c_str());
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            m_color = i;
            m_edit_color = i;
            m_edit_rgb[0] = pal[i].r / 255.0f;
            m_edit_rgb[1] = pal[i].g / 255.0f;
            m_edit_rgb[2] = pal[i].b / 255.0f;
            m_edit_alpha = pal[i].a / 255.0f;
            m_edit_roughness = pal[i].roughness;
            m_edit_emission = pal[i].emission;
            open_editor = true;
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    if (ImGui::Button(tr("+ Colour"))) {
        const model::PaletteEntry& base = m_color != 0 ? pal[m_color] : pal.back();
        std::string res;
        if (run(e, "model.palette.set",
                std::format("{{\"model\":{},\"entries\":[{{\"color\":\"#{:02x}{:02x}{:02x}\"}}]}}", d->id,
                            base.r, base.g, base.b),
                &res)) {
            d = e.models.active();
            if (d) {
                m_color = static_cast<u32>(d->model.palette.size() - 1);
            }
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("Right click: edit"));

    if (open_editor) {
        ImGui::OpenPopup("##edit_colour");
    }
    if (ImGui::BeginPopup("##edit_colour")) {
        d = e.models.active();
        if (d && m_edit_color < d->model.palette.size()) {
            ImGui::Text("%s %u", tr("Colour"), m_edit_color);
            ImGui::ColorPicker3("##picker", m_edit_rgb, ImGuiColorEditFlags_NoSidePreview);
            // One history step per edit: applied when the picker is released.
            auto set = [&](const std::string& field) {
                run(e, "model.palette.set",
                    std::format("{{\"model\":{},\"entries\":[{{\"index\":{},{}}}]}}", d->id, m_edit_color,
                                field));
            };
            auto set_color = [&] {
                set(std::format("\"color\":\"{}{:02x}\"", hex(m_edit_rgb),
                                static_cast<u32>(m_edit_alpha * 255.0f + 0.5f)));
            };
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                set_color();
            }
            constexpr const char* kMaterials[4] = {"Diffuse", "Metal", "Emissive", "Glass"};
            const model::Material material = d->model.palette[m_edit_color].material;
            const f32 width = ImGui::GetFontSize() * 9;
            ImGui::SetNextItemWidth(width);
            if (ImGui::BeginCombo(tr("Material"), tr(kMaterials[static_cast<usize>(material)]))) {
                for (usize i = 0; i < 4; ++i) {
                    const auto m = static_cast<model::Material>(i);
                    if (ImGui::Selectable(tr(kMaterials[i]), m == material) && m != material) {
                        // A glow of 0 would look like plain paint.
                        const bool light = m == model::Material::Emissive && m_edit_emission <= 0;
                        m_edit_emission = light ? 2.0f : m_edit_emission;
                        set(std::format("\"material\":\"{}\"{}", model::material_name(m),
                                        light ? ",\"emission\":2" : ""));
                    }
                }
                ImGui::EndCombo();
            }
            tip(tr("Studio and Sun show materials: metal, glass, glow"), Action::CycleShading,
                "model.palette.set");
            ImGui::SetNextItemWidth(width);
            ImGui::SliderFloat(tr("Roughness"), &m_edit_roughness, 0, 1, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                set(std::format("\"roughness\":{:.3f}", m_edit_roughness));
            }
            if (material == model::Material::Emissive) {
                ImGui::SetNextItemWidth(width);
                ImGui::SliderFloat(tr("Glow##strength"), &m_edit_emission, 0, 10, "%.1f",
                                   ImGuiSliderFlags_AlwaysClamp);
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    set(std::format("\"emission\":{:.2f}", m_edit_emission));
                }
            } else if (material == model::Material::Glass) {
                ImGui::SetNextItemWidth(width);
                ImGui::SliderFloat(tr("Opacity"), &m_edit_alpha, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    set_color();
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

// ---- history: undo steps with their source; click to go back or forward ----

void Editor::history(VfEngine& e) {
    if (!begin_panel(m_title_history, &m_show_history)) {
        ImGui::End();
        return;
    }
    const model::Document* d = e.models.active();
    if (!d) {
        ImGui::TextDisabled("%s", tr("No model open"));
        ImGui::End();
        return;
    }
    const auto& steps = d->history.steps();
    const usize pos = d->history.position();
    i64 target = -1; // wanted position
    if (ImGui::BeginChild("##steps", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()))) {
        if (ImGui::Selectable(tr("(original)"), pos == 0)) {
            target = 0;
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(steps.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const model::HistoryStep& s = steps[static_cast<usize>(i)];
                const bool applied = static_cast<usize>(i) < pos;
                const bool by_ai = s.source.starts_with("ai:");
                if (!applied) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                } else if (by_ai) { // agent edits stand out among the person's own
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
                }
                const std::string label =
                    std::format("{}  ({})##{}", s.label, source_label(*this, s.source), s.seq);
                if (ImGui::Selectable(label.c_str(), static_cast<usize>(i) + 1 == pos)) {
                    target = i + 1;
                }
                if (by_ai && ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(tr("Made by the AI agent %s"), s.source.c_str() + 3);
                }
                if (!applied || by_ai) {
                    ImGui::PopStyleColor();
                }
            }
        }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("%s: %zu / %zu  %.1f MB", tr("Steps"), pos, steps.size(),
                        static_cast<double>(d->history.bytes()) / (1024.0 * 1024.0));
    if (target >= 0 && static_cast<usize>(target) != pos) {
        const usize t = static_cast<usize>(target);
        if (t < pos) {
            undo(e, false, pos - t);
        } else {
            undo(e, true, t - pos);
        }
    }
    ImGui::End();
}

} // namespace vf::editor
