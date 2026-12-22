// The stand in the editor window (phase 3 E6a, chapter 11, "Стенд"): the mode the viewport has
// while the stand is the shown model. Everything is done with bench.* and family.* commands.
#include "app/stand.h"

#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "platform/window.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

using blocks::BlockType;
using render::Vec3;

constexpr platform::FileFilter kFamilyFilter[] = {{"VoxForge block family (*.vfblocks.toml)", "toml"}};
constexpr platform::FileFilter kModelFilter[] = {{"VoxForge model (*.vfmodel.toml)", "toml"}};
constexpr platform::FileFilter kStandFilter[] = {{"VoxForge stand (*.vfbench.toml)", "toml"}};

struct StandToolInfo {
    const char* name;
    const char* hint;
    Action action;
};
constexpr StandToolInfo kStandTools[] = {
    {"Place", "Puts the chosen block on the side under the mouse", Action::StandPlace},
    {"Erase", "Removes the block under the mouse", Action::StandErase},
    {"Pick", "Takes the block under the mouse, with its state (Ctrl+click in any tool)", Action::StandPick},
    {"Use", "Opens doors and gates, presses buttons", Action::StandUse},
};

std::string pos_json(IVec3 p) {
    return std::format("[{},{},{}]", p.x, p.y, p.z);
}

u8 look_direction(Vec3 d) {
    return std::abs(d.x) > std::abs(d.z) ? (d.x > 0 ? blocks::East : blocks::West)
                                         : (d.z > 0 ? blocks::South : blocks::North);
}

// Properties that rules compute: they are not offered for choosing.
bool computed(const BlockType& t, usize prop) {
    const i32 p = static_cast<i32>(prop);
    return std::any_of(t.rules.begin(), t.rules.end(), [&](const BlockType::BoundRule& r) {
        switch (r.kind) {
        case blocks::Rule::Kind::ConnectSides:
            return p == r.up || std::find(std::begin(r.sides), std::end(r.sides), p) != std::end(r.sides);
        case blocks::Rule::Kind::StairCorner:
            return p == t.corner;
        case blocks::Rule::Kind::InLine:
        case blocks::Rule::Kind::Pair:
            return p == r.property;
        case blocks::Rule::Kind::Orient:
            break;
        }
        return false;
    });
}

std::string joined(const std::vector<std::string>& v) {
    std::string out;
    for (const std::string& s : v) {
        out += (out.empty() ? "" : ", ") + s;
    }
    return out;
}

std::vector<std::string> split_names(std::string_view s) {
    std::vector<std::string> out;
    std::string word;
    for (const char c : std::string(s) + ",") {
        if (c == ',' || c == ' ') {
            if (!word.empty()) {
                out.push_back(std::move(word));
            }
            word.clear();
        } else {
            word += c;
        }
    }
    return out;
}

std::string model_label(const std::string& path) { // "C:/x/miner.vfmodel.toml" -> "miner"
    const std::string file = path.substr(path.find_last_of("/\\") + 1);
    return file.substr(0, file.find('.'));
}

std::string names_json(const std::vector<std::string>& v) {
    std::string out = "[";
    for (const std::string& s : v) {
        out += (out.size() > 1 ? "," : "") + jstr(s);
    }
    return out + "]";
}

} // namespace

const BlockType* Editor::stand_block(const VfEngine& e, const blocks::LoadedFamily** family) const {
    blocks::Cell c;
    std::string ignored;
    const blocks::LoadedFamily* f = nullptr;
    if (m_stand_block.empty() || !e.blocks.library.resolve(m_stand_block, &f, &c, &ignored)) {
        return nullptr;
    }
    if (family) {
        *family = f;
    }
    return c.type;
}

std::string Editor::stand_block_name(const VfEngine& e) const {
    std::string state;
    if (const BlockType* t = stand_block(e, nullptr)) {
        for (const auto& [name, value] : m_stand_state) {
            const i32 p = blocks::find_property(t->props(), name);
            u32 s = 0;
            if (p >= 0 && t->set(&s, p, value)) {
                state += (state.empty() ? "" : ",") + name + "=" + value;
            }
        }
    }
    return state.empty() ? m_stand_block : m_stand_block + "[" + state + "]";
}

void Editor::stand_action(VfEngine& e, Action a) {
    const BlockType* t = stand_block(e, nullptr);
    // The next value of a property; after the last one, back to the rules.
    const auto cycle = [&](i32 prop) {
        const blocks::Property& p = t->props()[static_cast<usize>(prop)];
        std::string& v = m_stand_state[p.name];
        const auto it = std::find(p.values.begin(), p.values.end(), v);
        if (it == p.values.end()) {
            v = p.values.front();
        } else if (it + 1 == p.values.end()) {
            m_stand_state.erase(p.name);
        } else {
            v = *(it + 1);
        }
    };
    switch (a) {
    case Action::StandPlace:
    case Action::StandErase:
    case Action::StandPick:
    case Action::StandUse:
        m_stand_tool = static_cast<u8>(static_cast<u32>(a) - static_cast<u32>(Action::StandPlace));
        break;
    case Action::StandRotate:
        if (t && (t->facing >= 0 || t->axis >= 0)) {
            cycle(t->facing >= 0 ? t->facing : t->axis);
        }
        break;
    case Action::StandNextState:
        if (t) { // the first property that is neither the direction nor computed
            for (usize i = 0; i < t->props().size(); ++i) {
                if (static_cast<i32>(i) != t->facing && static_cast<i32>(i) != t->axis && !computed(*t, i)) {
                    cycle(static_cast<i32>(i));
                    break;
                }
            }
        }
        break;
    case Action::StandLayout:
        run(e, "bench.layout", "{}");
        break;
    case Action::StandCheck:
        stand_check(e);
        break;
    default:
        break;
    }
}

void Editor::stand_check(VfEngine& e) {
    std::string result;
    if (!run(e, "bench.check", "{}", &result)) {
        return;
    }
    m_stand_issues.clear();
    yyjson_doc* doc = yyjson_read(result.data(), result.size(), 0);
    yyjson_val* root = yyjson_doc_get_root(doc);
    const u64 errors = yyjson_get_uint(yyjson_obj_get(root, "errors"));
    const u64 warnings = yyjson_get_uint(yyjson_obj_get(root, "warnings"));
    const u64 states = yyjson_get_uint(yyjson_obj_get(root, "states"));
    usize i, n;
    yyjson_val* o;
    yyjson_arr_foreach(yyjson_obj_get(root, "issues"), i, n, o) {
        StandIssue x;
        x.error = std::string_view(yyjson_get_str(yyjson_obj_get(o, "severity"))) == "error";
        x.text = std::format("{}: {}", yyjson_get_str(yyjson_obj_get(o, "block")),
                             yyjson_get_str(yyjson_obj_get(o, "message")));
        if (yyjson_val* pos = yyjson_obj_get(o, "pos")) {
            x.has_pos = true;
            x.pos = {static_cast<i32>(yyjson_get_int(yyjson_arr_get(pos, 0))),
                     static_cast<i32>(yyjson_get_int(yyjson_arr_get(pos, 1))),
                     static_cast<i32>(yyjson_get_int(yyjson_arr_get(pos, 2)))};
        }
        m_stand_issues.push_back(std::move(x));
    }
    yyjson_doc_free(doc);
    if (errors + warnings == 0) {
        notify(std::format("{} ({}: {})", tr("No mistakes found"), tr("states checked"), states), false);
    } else {
        notify(std::format("{}: {}, {}: {}", tr("Errors"), errors, tr("warnings"), warnings), errors > 0);
    }
}

void Editor::stand_tools(VfEngine& e, f32 w) {
    for (u32 i = 0; i < std::size(kStandTools); ++i) {
        const StandToolInfo& t = kStandTools[i];
        if (ImGui::Selectable(std::format("{}##stand{}", tr(t.name), i).c_str(), m_stand_tool == i)) {
            m_stand_tool = static_cast<u8>(i);
        }
        tip(tr(t.hint), t.action);
    }
    ImGui::Separator();
    if (ImGui::Button(tr("Lay Out"), ImVec2(w, 0))) {
        stand_action(e, Action::StandLayout);
    }
    tip(tr("Clears the stand and arranges what checks every block"), Action::StandLayout, "bench.layout");
    if (ImGui::Button(tr("Check"), ImVec2(w, 0))) {
        stand_check(e);
    }
    tip(tr("Looks for mistakes in every state and on the stand"), Action::StandCheck, "bench.check");
    if (ImGui::Button(tr("Clear"), ImVec2(w, 0))) {
        run(e, "bench.clear", "{}");
    }
    tip(nullptr, Action::None, "bench.clear");
    ImGui::Checkbox(tr("Raw states"), &m_stand_raw);
    tip(tr("Neighbour rules are off: a block keeps exactly the state you give it"));
    bool figure = e.blocks.mannequin;
    if (ImGui::Checkbox(tr("Figure 1.8 m"), &figure)) {
        run(e, "bench.show", std::format("{{\"mannequin\":{}}}", figure));
    }
    tip(tr("A person next to the stand, for scale"), Action::None, "bench.show");
    ImGui::Checkbox(tr("Labels"), &m_stand_labels);

    ImGui::SeparatorText(tr("Blocks"));
    if (e.blocks.library.families().empty()) {
        ImGui::TextWrapped("%s", tr("No family is open: Blocks > New Family"));
    }
    for (const auto& f : e.blocks.library.families()) {
        const std::string label =
            std::format("{}{}###family_{}", f->source.name, f->dirty ? " *" : "", f->source.name);
        if (!ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            continue;
        }
        for (const auto& t : f->blocks.types) {
            const std::string name = f->source.name + ":" + t->name;
            if (ImGui::Selectable(t->name.c_str(), m_stand_block == name)) {
                m_stand_block = name;
                m_stand_model.clear();
                m_stand_state.clear();
                m_stand_tool = 0;
            }
        }
        ImGui::TreePop();
    }
    ImGui::SeparatorText(tr("Models"));
    i32 remove = -1;
    for (usize i = 0; i < e.blocks.bench.models().size(); ++i) {
        const blocks::StandModel& m = e.blocks.bench.models()[i];
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton("x")) {
            remove = static_cast<i32>(i);
        }
        tip(tr("Take it off the stand"), Action::None, "bench.model.remove");
        ImGui::SameLine();
        ImGui::TextUnformatted(model_label(m.path).c_str());
        if (ImGui::IsItemHovered()) {
            m_stand_mark = m.pos;
            m_stand_marked = true;
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        run(e, "bench.model.remove", std::format("{{\"index\":{}}}", remove));
    }
    if (ImGui::Button(tr("Put a Model..."), ImVec2(w, 0))) {
        platform::window_file_dialog(m_window, kDialogStandModel, false, kModelFilter, 1, nullptr);
    }
    tip(tr("Choose a model file, then click where it stands. It faces you"), Action::None, "bench.model.add");
    if (!m_stand_issues.empty()) {
        ImGui::SeparatorText(tr("Found"));
        for (usize i = 0; i < m_stand_issues.size(); ++i) {
            const StandIssue& x = m_stand_issues[i];
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  x.error ? IM_COL32(255, 120, 110, 255) : IM_COL32(240, 200, 110, 255));
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(x.text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            if (x.has_pos && ImGui::IsItemHovered()) {
                m_stand_mark = x.pos;
                m_stand_marked = true;
            }
        }
    }
}

// Properties panel: the state to place, then what the family can change about the block.
void Editor::stand_properties(VfEngine& e) {
    const blocks::LoadedFamily* f = nullptr;
    const BlockType* t = stand_block(e, &f);
    if (!t) {
        ImGui::TextDisabled("%s", tr("Choose a block in the tools panel"));
        return;
    }
    const std::string family = jstr(f->source.name), block = jstr(t->name);
    ImGui::Text("%s", m_stand_block.c_str());
    ImGui::TextDisabled("%s: %u", tr("States"), t->count());
    // A family command rebuilds the block types: `t` and `f` die, so only one runs, at the end.
    std::string command, params;
    if (!t->props().empty() &&
        ImGui::CollapsingHeader(tr("State to place"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (usize i = 0; i < t->props().size(); ++i) {
            const blocks::Property& p = t->props()[i];
            if (computed(*t, i) && !m_stand_raw) {
                continue;
            }
            const auto set = m_stand_state.find(p.name);
            const std::string now = set == m_stand_state.end() ? tr("automatic") : set->second;
            if (ImGui::BeginCombo(p.name.c_str(), now.c_str())) {
                if (ImGui::Selectable(tr("automatic"), set == m_stand_state.end())) {
                    m_stand_state.erase(p.name);
                }
                for (const std::string& v : p.values) {
                    if (ImGui::Selectable(v.c_str(), v == now)) {
                        m_stand_state[p.name] = v;
                    }
                }
                ImGui::EndCombo();
            }
        }
    }
    if (!t->shape.params.empty() && ImGui::CollapsingHeader(tr("Shape"), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("%s", tr("in voxels, 1/16 of a block"));
        for (const blocks::Param& p : t->shape.params) {
            int v = p.value;
            if (ImGui::InputInt(p.name.c_str(), &v, 1, 4, ImGuiInputTextFlags_EnterReturnsTrue) &&
                v != p.value) {
                command = "family.put";
                params = std::format("{{\"family\":{},\"block\":{},\"params\":{{{}:{}}}}}", family, block,
                                     jstr(p.name), v);
            }
        }
    }
    const auto text_field = [&](const char* label, const std::string& value, std::string* out) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s", value.c_str());
        if (ImGui::InputText(label, buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
            *out = buf;
            return true;
        }
        return false;
    };
    if (ImGui::CollapsingHeader(tr("Neighbours"), ImGuiTreeNodeFlags_DefaultOpen)) {
        std::string text;
        if (text_field(tr("Own tags"), joined(t->shape.tags), &text)) {
            command = "family.put";
            params = std::format("{{\"family\":{},\"block\":{},\"tags\":{}}}", family, block,
                                 names_json(split_names(text)));
        }
        tip(tr("What neighbours look for when they join this block. Enter applies"));
        std::vector<blocks::Rule> rules = t->shape.rules;
        bool changed = false;
        for (usize i = 0; i < rules.size(); ++i) {
            blocks::Rule& r = rules[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::BulletText("%s", blocks::rule_name(r.kind));
            const bool tags =
                r.kind == blocks::Rule::Kind::ConnectSides || r.kind == blocks::Rule::Kind::InLine;
            if (tags && text_field(tr("joins tags"), joined(r.tags), &text)) {
                r.tags = split_names(text);
                changed = true;
            }
            if (r.kind == blocks::Rule::Kind::ConnectSides) {
                changed |= ImGui::Checkbox(tr("and full faces"), &r.full_face);
            }
            if (r.kind == blocks::Rule::Kind::Orient && !r.facing.empty()) {
                constexpr const char* kFacing[] = {"look", "look_opposite", "face"};
                if (ImGui::BeginCombo("facing", r.facing.c_str())) {
                    for (const char* v : kFacing) {
                        if (ImGui::Selectable(v, r.facing == v) && r.facing != v) {
                            r.facing = v;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            ImGui::PopID();
        }
        if (changed) {
            command = "family.put";
            params = std::format("{{\"family\":{},\"block\":{},\"rules\":{}}}", family, block,
                                 blocks::rules_json(rules));
        }
        if (ImGui::Button(tr("As in the shape"))) {
            command = "family.put";
            params =
                std::format("{{\"family\":{},\"block\":{},\"rules\":null,\"tags\":null}}", family, block);
        }
        tip(tr("Brings back the rules and tags of the shape"), Action::None, "family.put");
    }
    if (ImGui::CollapsingHeader(tr("Material of the family"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const blocks::SlotMaterial& m : f->source.material) {
            ImGui::PushID(m.slot.c_str());
            ImGui::SeparatorText(m.slot.c_str());
            if (!m.model.empty()) {
                ImGui::TextWrapped("%s", m.model.c_str());
            } else {
                if (ImGui::BeginCombo(tr("Pattern"), m.pattern.c_str())) {
                    for (const char* v : {"solid", "planks", "log", "stone", "bricks"}) {
                        if (ImGui::Selectable(v, m.pattern == v) && m.pattern != v) {
                            command = "family.set";
                            params =
                                std::format("{{\"family\":{},\"material\":{{{}:{{\"pattern\":\"{}\"}}}}}}",
                                            family, jstr(m.slot), v);
                        }
                    }
                    ImGui::EndCombo();
                }
                const std::string key = f->source.name + "/" + m.slot;
                f32 rgb[3];
                if (m_stand_color_key == key) { // being dragged
                    std::copy(std::begin(m_stand_rgb), std::end(m_stand_rgb), rgb);
                } else {
                    u8 r = 0, g = 0, b = 0, a = 255;
                    (void)model::parse_hex_color(m.color, &r, &g, &b, &a);
                    rgb[0] = static_cast<f32>(r) / 255.0f;
                    rgb[1] = static_cast<f32>(g) / 255.0f;
                    rgb[2] = static_cast<f32>(b) / 255.0f;
                }
                if (ImGui::ColorEdit3(tr("Colour"), rgb)) {
                    std::copy(std::begin(rgb), std::end(rgb), m_stand_rgb);
                    m_stand_color_key = key;
                }
                if (ImGui::IsItemDeactivatedAfterEdit() && m_stand_color_key == key) {
                    const auto byte = [](f32 v) {
                        return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255));
                    };
                    command = "family.set";
                    params = std::format(
                        "{{\"family\":{},\"material\":{{{}:{{\"color\":\"#{:02x}{:02x}{:02x}\"}}}}}}", family,
                        jstr(m.slot), byte(rgb[0]), byte(rgb[1]), byte(rgb[2]));
                    m_stand_color_key.clear();
                }
            }
            ImGui::PopID();
        }
    }
    if (!command.empty()) {
        run(e, command, params);
    }
}

void Editor::stand_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    m_stand_hit = false;
    if (!over_view) {
        return;
    }
    Vec3 o, d;
    viewport_ray(e, ev.mouse_x - static_cast<f32>(e.view.rect_x),
                 ev.mouse_y - static_cast<f32>(e.view.rect_y), e.view.rect_w, e.view.rect_h, &o, &d);
    const StandHit h = stand_pick(e, o, d);
    if (!h.hit) {
        return;
    }
    const bool pick = m_stand_tool == 2 || ev.ctrl;
    const bool place = m_stand_tool == 0 && !pick;
    m_stand_target = place && !h.floor ? h.block + blocks::kDirVec[h.face] : h.block;
    m_stand_hit = e.blocks.bench.inside(m_stand_target) && (place || !h.floor);
    if (!ev.left_pressed || ev.alt || !m_stand_hit) {
        return; // Alt+LMB orbits the camera
    }
    const std::string at = pos_json(m_stand_target);
    if (place && !m_stand_model.empty()) {
        run(e, "bench.model.add",
            std::format("{{\"path\":{},\"pos\":{},\"facing\":\"{}\"}}", jstr(m_stand_model), at,
                        blocks::kDirName[(look_direction(d) + 2) % 4]));
    } else if (place) {
        if (!stand_block(e, nullptr)) {
            notify(tr("Choose a block in the tools panel"), true);
            return;
        }
        run(e, "bench.place",
            std::format("{{\"cells\":[{{\"pos\":{},\"block\":{}}}],\"look\":\"{}\",\"face\":\"{}\",\"hit_y\":"
                        "{},\"raw\":{}}}",
                        at, jstr(stand_block_name(e)), blocks::kDirName[look_direction(d)],
                        blocks::kDirName[h.face], h.hit_y, m_stand_raw));
    } else if (pick) {
        const u16 id = e.blocks.bench.id(m_stand_target);
        const blocks::Cell c = e.blocks.bench.cell(id);
        if (c.type) {
            m_stand_model.clear();
            m_stand_block = e.blocks.bench.family(id)->source.name + ":" + c.type->name;
            m_stand_state.clear();
            for (usize i = 0; i < c.type->props().size(); ++i) {
                if (!computed(*c.type, i)) {
                    m_stand_state[c.type->props()[i].name] = c.type->value(c.state, static_cast<i32>(i));
                }
            }
            m_stand_tool = 0;
        }
    } else if (m_stand_tool == 1) {
        run(e, "bench.place",
            std::format("{{\"cells\":[{{\"pos\":{},\"block\":\"air\"}}],\"raw\":{}}}", at, m_stand_raw));
    } else {
        run(e, "bench.interact", std::format("{{\"pos\":{}}}", at));
    }
}

void Editor::stand_overlay(VfEngine& e) {
    if (e.view.rect_w == 0) {
        return;
    }
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    const IVec3 origin = stand_origin(e);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const auto screen = [&](Vec3 p, ImVec2* out) {
        f32 x = 0, y = 0;
        if (!proj.project(p, &x, &y)) {
            return false;
        }
        *out = {vp->Pos.x + (x + static_cast<f32>(e.view.rect_x)) / scale.x,
                vp->Pos.y + (y + static_cast<f32>(e.view.rect_y)) / scale.y};
        return true;
    };
    const auto corner = [&](IVec3 block) {
        const IVec3 v{origin.x + block.x * blocks::kCell, origin.y + block.y * blocks::kCell,
                      origin.z + block.z * blocks::kCell};
        return Vec3{static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
    };
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 lo{vp->Pos.x + static_cast<f32>(e.view.rect_x) / scale.x,
                    vp->Pos.y + static_cast<f32>(e.view.rect_y) / scale.y};
    dl->PushClipRect(lo, {lo.x + static_cast<f32>(e.view.rect_w) / scale.x,
                          lo.y + static_cast<f32>(e.view.rect_h) / scale.y});
    const auto box = [&](IVec3 a, IVec3 b, ImU32 color, f32 width) { // corners in blocks
        for (u32 i = 0; i < 8; ++i) {
            for (u32 axis = 0; axis < 3; ++axis) {
                if ((i >> axis) & 1) {
                    continue;
                }
                const auto at = [&](u32 bits) {
                    return corner({bits & 1 ? b.x : a.x, bits & 2 ? b.y : a.y, bits & 4 ? b.z : a.z});
                };
                ImVec2 p, q;
                if (screen(at(i), &p) && screen(at(i | 1u << axis), &q)) {
                    dl->AddLine(p, q, color, width);
                }
            }
        }
    };
    const IVec3 size = e.blocks.bench.size();
    box({0, 0, 0}, {size.x, 0, size.z}, IM_COL32(160, 170, 190, 120), 1.0f); // the floor
    if (m_stand_hit) {
        constexpr ImU32 kColors[4] = {IM_COL32(120, 230, 130, 255), IM_COL32(255, 110, 90, 255),
                                      IM_COL32(120, 190, 255, 255), IM_COL32(255, 220, 110, 255)};
        box(m_stand_target, m_stand_target + IVec3{1, 1, 1}, kColors[m_stand_tool], 2.0f);
    }
    if (m_stand_marked) {
        box(m_stand_mark, m_stand_mark + IVec3{1, 1, 1}, IM_COL32(255, 80, 200, 255), 3.0f);
        m_stand_marked = false;
    }
    if (m_stand_labels) {
        for (const blocks::Label& l : e.blocks.bench.labels) {
            ImVec2 p;
            if (!screen(corner(l.pos + IVec3{0, 2, 0}), &p)) {
                continue;
            }
            const ImVec2 s = ImGui::CalcTextSize(l.text.c_str());
            dl->AddRectFilled({p.x - 3, p.y - 1}, {p.x + s.x + 3, p.y + s.y + 1}, IM_COL32(20, 20, 22, 170),
                              3);
            dl->AddText(p, IM_COL32(220, 225, 235, 255), l.text.c_str());
        }
    }
    dl->PopClipRect();
}

std::string Editor::stand_hint(const VfEngine& e) const {
    std::string out = tr(kStandTools[m_stand_tool].hint);
    if (m_stand_tool == 0 && !m_stand_model.empty()) {
        out = model_label(m_stand_model);
    } else if (m_stand_tool == 0 && !m_stand_block.empty()) {
        out = std::format("{}  |  {} {}  {} {}", stand_block_name(e), m_keymap.hint(Action::StandRotate),
                          tr(action_info(Action::StandRotate).label), m_keymap.hint(Action::StandNextState),
                          tr(action_info(Action::StandNextState).label));
    }
    if (m_stand_hit) {
        const u16 id = e.blocks.bench.id(m_stand_target);
        if (id != 0) {
            out = e.blocks.bench.name(id) + "  |  " + out;
        }
    }
    return out;
}

void Editor::blocks_menu(VfEngine& e) {
    if (!ImGui::BeginMenu(tr("Blocks"))) {
        return;
    }
    const bool shown = stand_active(e);
    if (ImGui::MenuItem(tr("Show the Stand"), nullptr, shown)) {
        run(e, e.blocks.open ? "bench.show" : "bench.new", "{}");
    }
    tip(tr("A place to put blocks next to each other and check them"), Action::None, "bench.new");
    if (ImGui::MenuItem(tr("Lay Out"), key_hint(Action::StandLayout), false,
                        !e.blocks.library.families().empty())) {
        stand_action(e, Action::StandLayout);
    }
    tip(tr("Clears the stand and arranges what checks every block"), Action::None, "bench.layout");
    if (ImGui::MenuItem(tr("Check"), key_hint(Action::StandCheck), false, e.blocks.open)) {
        stand_check(e);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(tr("New Family..."))) {
        open_command_form(e, "family.new", "name", "oak");
    }
    tip(tr("One material in many shapes: block, slab, stairs, fence, ..."), Action::None, "family.new");
    if (ImGui::MenuItem(tr("Add Block to a Family..."), nullptr, false,
                        !e.blocks.library.families().empty())) {
        open_command_form(e, "family.put", "shape", "door");
    }
    tip(nullptr, Action::None, "family.put");
    if (ImGui::MenuItem(tr("Open Family..."))) {
        platform::window_file_dialog(m_window, kDialogOpen, false, kFamilyFilter, 1, nullptr);
    }
    tip(nullptr, Action::None, "family.open");
    for (const auto& f : e.blocks.library.families()) {
        const std::string label =
            std::format("{} {}{}", tr("Save Family"), f->source.name, f->dirty ? " *" : "");
        if (ImGui::MenuItem(label.c_str())) {
            save_family(e, f->source.name);
        }
    }
    if (ImGui::MenuItem(tr("Write to a Content Pack..."), nullptr, false,
                        !e.blocks.library.families().empty())) {
        open_command_form(e, "family.bake", "family", e.blocks.library.families()[0]->source.name);
    }
    tip(tr("Block types and shapes the game loads"), Action::None, "family.bake");
    ImGui::Separator();
    if (ImGui::MenuItem(tr("New Box Model..."))) {
        open_command_form(e, "box.new", "name", "door");
    }
    tip(tr("Boxes with textures: doors, plants, thin and turned parts"), Action::None, "box.new");
    if (e.boxes.open && ImGui::MenuItem(tr("Show the Box Model"), nullptr, boxes_active(e))) {
        run(e, "box.show", "{}");
    }
    ImGui::Separator();
    if (ImGui::MenuItem(tr("Open Stand..."))) {
        platform::window_file_dialog(m_window, kDialogOpen, false, kStandFilter, 1, nullptr);
    }
    tip(nullptr, Action::None, "bench.open");
    if (ImGui::MenuItem(tr("Save Stand"), nullptr, false, e.blocks.open)) {
        save_stand(e, false);
    }
    tip(nullptr, Action::None, "bench.save");
    ImGui::EndMenu();
}

void Editor::save_family(VfEngine& e, const std::string& name) {
    const blocks::LoadedFamily* f = e.blocks.library.find_family(name);
    if (!f) {
        return;
    }
    if (f->source.path.empty()) {
        m_dialog_family = name;
        platform::window_file_dialog(m_window, kDialogSaveFamily, true, kFamilyFilter, 1,
                                     (name + std::string(blocks::kFamilyExt)).c_str());
    } else if (run(e, "family.save", std::format("{{\"family\":{}}}", jstr(name)))) {
        notify(std::format("{} {}", tr("Saved"), f->source.path), false);
    }
}

void Editor::save_stand(VfEngine& e, bool save_as) {
    if (save_as || e.blocks.bench.path.empty()) {
        const std::string name =
            e.blocks.bench.path.empty() ? "stand" + std::string(blocks::kBenchExt) : e.blocks.bench.path;
        platform::window_file_dialog(m_window, kDialogSaveStand, true, kStandFilter, 1, name.c_str());
    } else if (run(e, "bench.save", "{}")) {
        notify(std::format("{} {}", tr("Saved"), e.blocks.bench.path), false);
    }
}

std::vector<Editor::UnsavedBlocks> Editor::unsaved_blocks(const VfEngine& e) const {
    std::vector<UnsavedBlocks> out; // families first: the stand refers to their files
    for (const auto& f : e.blocks.library.families()) {
        if (f->dirty) {
            out.push_back({std::format("{} {}", tr("family"), f->source.name), !f->source.path.empty(),
                           "family.save", std::format("{{\"family\":{}}}", jstr(f->source.name))});
        }
    }
    if (e.blocks.open && e.blocks.bench.dirty) {
        out.push_back({tr("the stand"), !e.blocks.bench.path.empty(), "bench.save", "{}"});
    }
    if (e.boxes.open && e.boxes.dirty) {
        out.push_back({std::format("{} {}", tr("block model"), e.boxes.model.name), !e.boxes.path.empty(),
                       "box.save", "{}"});
    }
    return out;
}

} // namespace vf::editor
