// Editor actions and keys (phase 3 E2.4; chapter 11, ADR-037): one dispatcher for every hotkey,
// Shift+R (repeat the last action), the keymap file and Settings > Keys, tooltips that name the
// key and the engine command of an item.
#include "app/engine.h"
#include "core/log.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "platform/platform.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <format>
#include <imgui.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

constexpr usize kMaxKeymapFile = 1u << 20;
constexpr usize kMaxRecent = 8;

// Commands a person repeats with Shift+R (Blender's "Repeat Last"). Brush dabs, selection clicks,
// part property edits and document commands are not discrete actions worth repeating.
constexpr std::string_view kRepeatable[] = {
    "model.fill_box",
    "model.primitive",
    "model.line",
    "model.flood_fill",
    "model.paint",
    "model.set_voxels",
    "model.selection.delete",
    "model.selection.paint",
    "model.transform_selection",
    "model.paste",
    "model.part.add",
    "model.part.duplicate",
    "model.part.transform",
    "model.part.separate",
};

bool repeatable(std::string_view name, std::string_view params) {
    if (name == "model.select") { // growing and shrinking step by step is worth a key
        return params.find("\"by\":\"grow\"") != std::string_view::npos ||
               params.find("\"by\":\"shrink\"") != std::string_view::npos;
    }
    return std::find(std::begin(kRepeatable), std::end(kRepeatable), name) != std::end(kRepeatable);
}

// The same params aimed at the model and part that are active now.
std::string retarget(std::string_view params, u32 model, u32 part) {
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    if (!doc) {
        return std::string(params);
    }
    yyjson_mut_doc* m = yyjson_doc_mut_copy(doc, nullptr);
    yyjson_doc_free(doc);
    yyjson_mut_val* root = yyjson_mut_doc_get_root(m);
    if (yyjson_mut_is_obj(root)) {
        if (model && yyjson_mut_obj_get(root, "model")) {
            yyjson_mut_obj_remove_key(root, "model");
            yyjson_mut_obj_add_uint(m, root, "model", model);
        }
        if (part && yyjson_mut_obj_get(root, "part")) {
            yyjson_mut_obj_remove_key(root, "part");
            yyjson_mut_obj_add_uint(m, root, "part", part);
        }
    }
    usize len = 0;
    char* text = yyjson_mut_write(m, 0, &len);
    std::string out = text ? std::string(text, len) : std::string(params);
    std::free(text);
    yyjson_mut_doc_free(m);
    return out;
}

const char* context_label(ActionContext c) {
    switch (c) {
    case ActionContext::Global:
        return "Everywhere";
    case ActionContext::Edit:
        return "Edit Mode";
    case ActionContext::Object:
        return "Object Mode";
    case ActionContext::Stand:
        return "Stand";
    case ActionContext::Boxes:
        return "Boxes";
    case ActionContext::Plan:
        return "Project Plan";
    case ActionContext::Stages:
        return "Stages of the Game";
    case ActionContext::Board:
        return "Content Board";
    case ActionContext::Wiki:
        return "Encyclopedia";
    case ActionContext::Pose:
        return "Pose Mode";
    default:
        return "All Modes";
    }
}

bool contains_nocase(std::string_view hay, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    auto lower = [](unsigned char c) {
        return c < 128 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
    };
    for (usize i = 0; i + needle.size() <= hay.size(); ++i) {
        usize j = 0;
        while (j < needle.size() && lower(static_cast<unsigned char>(hay[i + j])) ==
                                        lower(static_cast<unsigned char>(needle[j]))) {
            ++j;
        }
        if (j == needle.size()) {
            return true;
        }
    }
    return false;
}

} // namespace

// ---- dispatch ----

void Editor::hotkeys(VfEngine& e, const platform::WindowEvents& ev) {
    // A modal transform owns the keys (axis, digits, Enter, Esc); a text field owns typing.
    if (ImGui::GetIO().WantTextInput || m_modal != kModalNone) {
        return;
    }
    for (u32 i = 0; i < ev.key_count; ++i) {
        const Action a =
            e.stages.shown    ? m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, ActionContext::Stages)
            : e.board.shown   ? m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, ActionContext::Board)
            : e.wiki.shown    ? m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, ActionContext::Wiki)
            : e.plan.shown    ? m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, ActionContext::Plan)
            : stand_active(e) ? m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, ActionContext::Stand)
            : boxes_active(e) ? m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, ActionContext::Boxes)
                              : m_keymap.find({ev.keys[i].key, ev.keys[i].mods}, m_object_mode, m_pose_mode);
        if (a != Action::None && (!page_shown(e) || page_action_available(e, a))) {
            do_action(e, a, ev);
        }
        if (m_modal != kModalNone) {
            return; // the rest of the keys of this poll go to the transform next frame
        }
    }
}

bool Editor::page_shown(const VfEngine& e) {
    return e.plan.shown || e.wiki.shown || e.board.shown || e.stages.shown;
}

// The model behind a page must not change unseen.
bool Editor::page_action_available(const VfEngine& e, Action a) {
    const ActionContext page = e.stages.shown  ? ActionContext::Stages
                               : e.board.shown ? ActionContext::Board
                               : e.wiki.shown  ? ActionContext::Wiki
                                               : ActionContext::Plan;
    return action_info(a).context == page || a == Action::ToggleBoard || a == Action::ToggleStages ||
           a == Action::TogglePlan || a == Action::ToggleWiki || a == Action::Undo || a == Action::Redo ||
           a == Action::CommandSearch || a == Action::FileOpen || a == Action::Quit;
}

bool Editor::action_available(VfEngine& e, Action a) const {
    const ActionContext c = action_info(a).context;
    if (page_shown(e) || c == ActionContext::Plan || c == ActionContext::Wiki || c == ActionContext::Board ||
        c == ActionContext::Stages) {
        return page_shown(e) && page_action_available(e, a);
    }
    if (stand_active(e) || c == ActionContext::Stand) {
        return stand_active(e) && (c == ActionContext::Global || c == ActionContext::Stand);
    }
    if (boxes_active(e) || c == ActionContext::Boxes) {
        return boxes_active(e) && (c == ActionContext::Global || c == ActionContext::Boxes);
    }
    if ((c == ActionContext::Edit && (m_object_mode || m_pose_mode)) ||
        (c == ActionContext::Pose && !m_pose_mode)) {
        return false;
    }
    if (c == ActionContext::Object && !m_object_mode) {
        return false;
    }
    if (c == ActionContext::Global) {
        return true;
    }
    return e.models.active() != nullptr;
}

void Editor::select_tool(VfEngine& e, u8 tool) {
    finish_stroke(e);
    m_tool = static_cast<Tool>(tool);
}

void Editor::do_action(VfEngine& e, Action a, const platform::WindowEvents& ev) {
    model::Document* d = e.models.active();
    auto select = [&](const char* by) {
        if (d) {
            run(e, "model.select", std::format("{{\"model\":{},\"by\":\"{}\"}}", d->id, by));
        }
    };
    const bool has_selection = d && d->selection.count() > 0;
    switch (a) {
    case Action::None:
    case Action::Count:
        break;
    case Action::StandPlace:
    case Action::StandErase:
    case Action::StandPick:
    case Action::StandUse:
    case Action::StandRotate:
    case Action::StandNextState:
    case Action::StandLayout:
    case Action::StandCheck:
        stand_action(e, a);
        break;
    case Action::BoxEdit:
    case Action::BoxPaint:
    case Action::BoxFill:
    case Action::BoxPick:
    case Action::BoxAdd:
    case Action::BoxDuplicate:
    case Action::BoxDelete:
        box_action(e, a);
        break;
    case Action::PlanAdd:
    case Action::PlanDelete:
    case Action::PlanFit:
        plan_action(e, a);
        break;
    case Action::WikiAdd:
    case Action::WikiDelete:
    case Action::WikiFind:
    case Action::WikiBack:
    case Action::WikiForward:
        wiki_action(e, a);
        break;
    case Action::BoardAdd:
    case Action::BoardDelete:
    case Action::BoardFit:
        board_action(e, a);
        break;
    case Action::StagesAdd:
        stages_add(e);
        break;
    case Action::ToggleStages:
        toggle_stages(e);
        break;
    case Action::ToggleBoard:
        toggle_board(e);
        break;
    case Action::ToggleWiki:
        toggle_wiki(e);
        break;
    case Action::TogglePlan:
        toggle_plan(e);
        break;
    case Action::FileNew:
        new_model(e);
        break;
    case Action::FileOpen:
        open_dialog(false);
        break;
    case Action::FileSave:
        if (stand_active(e)) {
            save_stand(e, false);
        } else if (boxes_active(e)) {
            save_box(e, false);
        } else if (d) {
            save(e, d->id, false);
        }
        break;
    case Action::FileSaveAs:
        if (stand_active(e)) {
            save_stand(e, true);
        } else if (boxes_active(e)) {
            save_box(e, true);
        } else if (d) {
            save(e, d->id, true);
        }
        break;
    case Action::FileSaveIncremental:
        if (d && !stand_active(e) && !boxes_active(e)) {
            save(e, d->id, false, true);
        }
        break;
    case Action::FileClose:
        if (d) {
            close_model(e, d->id);
        }
        break;
    case Action::Quit:
        request_quit(e);
        break;
    case Action::Undo:
        undo(e, false);
        break;
    case Action::Redo:
        undo(e, true);
        break;
    case Action::CommandSearch:
        m_open_search = true;
        break;
    case Action::RepeatLast:
        repeat_last(e, ev);
        break;
    case Action::ToggleMode:
        if (!stand_active(e) && !boxes_active(e)) {
            set_mode(e, !m_object_mode);
        }
        break;
    case Action::TogglePose:
        if (!stand_active(e) && !boxes_active(e)) {
            set_pose_mode(e, !m_pose_mode);
        }
        break;
    case Action::LocalView:
        local_view(e);
        break;
    case Action::ToggleXRay:
        run(e, "view.options", std::format("{{\"xray\":{}}}", e.view.xray ? "false" : "true"));
        break;
    case Action::CycleShading: {
        constexpr const char* kNext[4] = {"studio", "sun", "game", "solid"};
        run(e, "view.options",
            std::format("{{\"shading\":\"{}\"}}", kNext[static_cast<usize>(e.view.light.shading)]));
        break;
    }
    case Action::ToolPencil:
    case Action::ToolEraser:
    case Action::ToolPaint:
    case Action::ToolFill:
    case Action::ToolEyedropper:
    case Action::ToolSculpt:
    case Action::ToolSelectBox:
    case Action::ToolSelectLasso:
    case Action::ToolSelectWand:
    case Action::ToolSelectFace:
    case Action::ToolRuler:
        select_tool(e, static_cast<u8>(static_cast<u32>(a) - static_cast<u32>(Action::ToolPencil)));
        break;
    case Action::BrushSmaller:
        if (m_tool == Tool::Sculpt) {
            m_sculpt_radius = std::max(1, m_sculpt_radius - 1);
        } else {
            m_brush_radius = std::max(0, m_brush_radius - 1);
        }
        break;
    case Action::BrushBigger:
        if (m_tool == Tool::Sculpt) {
            m_sculpt_radius = std::min(48, m_sculpt_radius + 1); // model::kMaxSculptRadius
        } else {
            m_brush_radius = std::min(32, m_brush_radius + 1);
        }
        break;
    case Action::SymmetryX:
    case Action::SymmetryY:
    case Action::SymmetryZ: {
        const u32 axis = static_cast<u32>(a) - static_cast<u32>(Action::SymmetryX);
        m_symmetry[axis] = !m_symmetry[axis];
        break;
    }
    case Action::SelectAll:
        select("all");
        break;
    case Action::SelectNone:
        select("none");
        break;
    case Action::SelectInvert:
        select("invert");
        break;
    case Action::SelectGrow:
        select("grow");
        break;
    case Action::SelectShrink:
        select("shrink");
        break;
    case Action::SelectionDelete:
        if (has_selection) {
            run(e, "model.selection.delete", std::format("{{\"model\":{}}}", d->id));
        }
        break;
    case Action::Extrude:
        extrude(e);
        break;
    case Action::Separate:
        if (d) {
            run(e, "model.part.separate", std::format("{{\"model\":{}}}", d->id));
        }
        break;
    case Action::Copy:
        if (d) {
            run(e, "model.copy", std::format("{{\"model\":{}}}", d->id));
        }
        break;
    case Action::Paste:
        if (d) {
            paste(e);
        }
        break;
    case Action::AddShape:
        m_open_add_menu = true;
        break;
    case Action::LastOperationPanel:
        m_last_op_open = !m_last_op_open;
        break;
    case Action::Move:
        if (m_pose_mode || m_object_mode || has_selection) {
            begin_modal(e, kModalMove, ev);
        }
        break;
    case Action::Rotate:
        if (m_pose_mode || m_object_mode || has_selection) {
            begin_modal(e, kModalRotate, ev);
        }
        break;
    case Action::Scale:
        if (m_object_mode) {
            begin_modal(e, kModalScale, ev);
        }
        break;
    case Action::Duplicate:
        if (m_object_mode && d && run(e, "model.part.duplicate", std::format("{{\"model\":{}}}", d->id))) {
            m_part_sel.clear();
            begin_modal(e, kModalMove, ev); // Blender: the copy follows the mouse
            m_duplicate_move = m_modal == kModalMove;
        }
        break;
    case Action::Join:
        join_parts(e);
        break;
    case Action::Hide:
        hide_parts(e, 0);
        break;
    case Action::HideOthers:
        hide_parts(e, 1);
        break;
    case Action::ShowAll:
        hide_parts(e, 2);
        break;
    case Action::DeleteParts:
        delete_parts(e);
        break;
    case Action::SelectAllParts:
        if (d) {
            m_part_sel.clear();
            m_part_sel_doc = d->id;
            for (const model::Part& p : d->model.parts) {
                if (p.visible) {
                    m_part_sel.push_back(p.id);
                }
            }
        }
        break;
    case Action::SelectNoParts:
        select_part(e, 0, false);
        break;
    case Action::ScaleBones:
        begin_modal(e, kModalScale, ev);
        break;
    case Action::AddBone:
        add_bone(e);
        break;
    case Action::DeleteBone:
        if (!m_tl_hovered || !delete_keys(e)) {
            delete_bones(e);
        }
        break;
    case Action::SelectAllBones:
        select_bone(e, 0, false);
        for (usize i = 0; d && i < d->model.rig.bones.size(); ++i) {
            m_bone_sel.push_back(d->model.rig.bones[i].id);
        }
        break;
    case Action::SelectNoBones:
        select_bone(e, 0, false);
        break;
    case Action::InsertKey:
        insert_keys(e, 7);
        break;
    case Action::ResetPose:
        reset_pose(e);
        break;
    case Action::MirrorPose:
        mirror_pose(e);
        break;
    case Action::PlayStop:
        toggle_play(e);
        break;
    case Action::NextFrame:
    case Action::PreviousFrame: {
        const model::Clip* c = d ? d->model.rig.find_clip(d->clip) : nullptr;
        if (c) {
            const f32 step = a == Action::NextFrame ? 1.0f : -1.0f;
            show_frame(e, std::clamp(std::round(d->frame) + step, 0.0f, static_cast<f32>(c->length)));
        }
        break;
    }
    case Action::NextKey:
        jump_key(e, 1);
        break;
    case Action::PreviousKey:
        jump_key(e, -1);
        break;
    }
}

// ---- Shift+R ----

void Editor::remember_repeat(std::string_view name, std::string_view params) {
    if (m_repeat_depth > 0) {
        return;
    }
    if (m_force_repeat || (!m_stroke && m_modal == kModalNone && repeatable(name, params))) {
        m_repeat.kind = RepeatOp::Command;
        m_repeat.name = name;
        m_repeat.params = params;
    }
    m_force_repeat = false;
}

void Editor::repeat_last(VfEngine& e, const platform::WindowEvents& /*ev*/) {
    model::Document* d = e.models.active();
    if (m_repeat.kind == RepeatOp::None) {
        notify(tr("Nothing to repeat yet"), false);
        return;
    }
    ++m_repeat_depth;
    if (m_repeat.kind == RepeatOp::Command) {
        run(e, m_repeat.name, retarget(m_repeat.params, d ? d->id : 0, d ? d->active_part : 0));
    } else if (d) {
        bool ok = true;
        if (m_repeat.kind == RepeatOp::DuplicateMove) {
            ok = run(e, "model.part.duplicate", std::format("{{\"model\":{}}}", d->id));
            m_part_sel.clear(); // the copy is the active part: it moves alone
        }
        const std::vector<u32> parts = selected_parts(e);
        if (ok && !parts.empty()) {
            run(e, "model.history.begin_group", std::format("{{\"model\":{},\"label\":\"move\"}}", d->id));
            for (const u32 id : parts) {
                const model::Part* p = d->model.find_part(id);
                const IVec3 o = p->offset + m_repeat.delta;
                run(e, "model.part.set",
                    std::format("{{\"model\":{},\"part\":{},\"offset\":[{},{},{}]}}", d->id, id, o.x, o.y,
                                o.z));
            }
            run(e, "model.history.end_group", std::format("{{\"model\":{}}}", d->id));
        }
    }
    --m_repeat_depth;
}

// ---- keymap file ----

void Editor::load_keymap() {
    m_keymap.reset();
    if (!platform::file_exists(m_keymap_path)) {
        return;
    }
    std::string text, error;
    if (!platform::file_read_all(m_keymap_path, &text, kMaxKeymapFile, &error)) {
        VF_WARN("editor", "keymap: {}", error);
        notify(std::format("{}: {}", tr("Keymap"), error), true);
        return;
    }
    std::vector<std::string> warnings;
    m_keymap.load_toml(text, m_keymap_path, &warnings);
    for (const std::string& w : warnings) {
        VF_WARN("editor", "keymap: {}", w);
    }
    if (!warnings.empty()) {
        notify(std::format("{}: {}", tr("Keymap"), warnings.front()), true);
    }
}

void Editor::save_keymap() {
    std::string error;
    if (!platform::file_write_atomic(m_keymap_path, m_keymap.to_toml(), &error)) {
        VF_WARN("editor", "keymap: {}", error);
        notify(std::format("{}: {}", tr("Keymap"), error), true);
    }
}

// ---- Settings > Keys ----

void Editor::capture_key(const platform::WindowEvents& ev) {
    if (ev.key_count == 0) {
        return;
    }
    const platform::KeyPress k = ev.keys[0];             // the first key pressed is the new binding
    if (k.key != platform::Key::Escape || k.mods != 0) { // Esc alone cancels
        m_keymap.set(m_capture_action, m_capture_slot, {k.key, k.mods});
        save_keymap();
    }
    m_capture_action = Action::None;
}

void Editor::keys_settings(VfEngine& /*e*/) {
    ImGui::TextWrapped("%s", tr("Click a key to change it, then press the new key with its modifiers. Esc "
                                "cancels, right click removes the key. Keys are physical: the keyboard "
                                "layout does not matter."));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::InputTextWithHint("##keys_filter", tr("Filter"), m_keys_filter, sizeof(m_keys_filter));
    ImGui::SameLine();
    if (ImGui::Button(tr("Reset All"))) {
        m_keymap.reset();
        m_capture_action = Action::None;
        save_keymap();
    }
    ImGui::TextDisabled("%s", m_keymap_path.c_str());

    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("##keymap", 4, flags, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        return;
    }
    const f32 key_w = ImGui::GetFontSize() * 7.5f;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Action"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Key"), ImGuiTableColumnFlags_WidthFixed, key_w);
    ImGui::TableSetupColumn(tr("Second Key"), ImGuiTableColumnFlags_WidthFixed, key_w);
    ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
    ImGui::TableHeadersRow();
    const ActionContext order[] = {ActionContext::Global, ActionContext::Both,  ActionContext::Edit,
                                   ActionContext::Object, ActionContext::Pose,  ActionContext::Stand,
                                   ActionContext::Boxes,  ActionContext::Plan,  ActionContext::Wiki,
                                   ActionContext::Board,  ActionContext::Stages};
    for (const ActionContext ctx : order) {
        bool header = false;
        for (u32 i = 1; i < kActionCount; ++i) {
            const Action a = static_cast<Action>(i);
            const ActionInfo& info = action_info(a);
            if (info.context != ctx) {
                continue;
            }
            if (m_keys_filter[0] && !contains_nocase(tr(info.label), m_keys_filter) &&
                !contains_nocase(info.label, m_keys_filter) && !contains_nocase(info.id, m_keys_filter) &&
                !contains_nocase(m_keymap.hint(a), m_keys_filter)) {
                continue;
            }
            if (!header) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextDisabled("%s", tr(context_label(ctx)));
                header = true;
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(tr(info.label));
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s%s%s", info.id, info.command[0] ? "\n" : "", info.command);
            }
            for (u32 s = 0; s < kBindingSlots; ++s) {
                ImGui::TableSetColumnIndex(static_cast<int>(1 + s));
                ImGui::PushID(static_cast<int>(s));
                const bool waiting = m_capture_action == a && m_capture_slot == s;
                const Action other = m_keymap.conflict(a, s);
                std::string label;
                if (waiting) {
                    label = tr("Press a key...");
                } else {
                    const KeyBinding b = m_keymap.get(a, s);
                    label = b.bound() ? binding_label(b) : "-";
                }
                if (other != Action::None) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
                }
                if (waiting) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                }
                if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) {
                    m_capture_action = a;
                    m_capture_slot = s;
                }
                if (waiting) {
                    ImGui::PopStyleColor();
                }
                if (other != Action::None) {
                    ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip(tr("Also bound to: %s"), tr(action_info(other).label));
                    }
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                    m_keymap.set(a, s, {});
                    m_capture_action = Action::None;
                    save_keymap();
                }
                ImGui::PopID();
            }
            ImGui::TableSetColumnIndex(3);
            if (!m_keymap.is_default(a)) {
                if (ImGui::Button("x", ImVec2(-1, 0))) {
                    m_keymap.reset(a);
                    save_keymap();
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", tr("Back to the default key"));
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

// ---- tooltips ----

const char* Editor::key_hint(Action a) {
    m_hint_buf = m_keymap.hint(a);
    return m_hint_buf.c_str();
}

void Editor::tip(const char* text, Action a, const char* command) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) {
        return;
    }
    const std::string key = a != Action::None ? m_keymap.hint(a) : std::string();
    if (!command && a != Action::None) {
        command = action_info(a).command;
    }
    const bool show_cmd = m_cmd_tooltips && command && command[0];
    if (!text && key.empty() && !show_cmd) {
        return;
    }
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    if (text) {
        ImGui::TextUnformatted(text);
    }
    if (!key.empty()) {
        ImGui::TextDisabled("%s: %s", tr("Key"), key.c_str());
    }
    if (show_cmd) {
        ImGui::TextDisabled("%s: %s", tr("Command"), command);
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

void Editor::push_recent(std::string id) {
    std::erase(m_recent, id);
    m_recent.insert(m_recent.begin(), std::move(id));
    if (m_recent.size() > kMaxRecent) {
        m_recent.resize(kMaxRecent);
    }
}

} // namespace vf::editor
