// The box model in the editor window (phase 3 E6b, chapter 11, "Формы блоков и текстуры", ADR-052):
// boxes by hand, UV on the picture, pixels painted on the picture or on the model itself. Everything is
// done with box.* commands.
#include "app/boxes.h"

#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "platform/window.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <map>
#include <set>

namespace vf::editor {
namespace {

using blocks::BoxElement;
using blocks::BoxFace;
using render::Vec3;

struct BoxToolInfo {
    const char* name;
    const char* hint;
    Action action;
};
constexpr BoxToolInfo kTools[] = {
    {"Edit Boxes", "Click selects a box; drag a side to pull it, Shift+drag moves the box along that side",
     Action::BoxEdit},
    {"Paint Pixels", "Paints on the model or on the picture", Action::BoxPaint},
    {"Fill Area", "Fills an area of one colour", Action::BoxFill},
    {"Pick Colour", "Takes the colour of a pixel (Ctrl+click in the painting tools)", Action::BoxPick},
};
constexpr const char* kFaceLabel[6] = {"North", "East", "South", "West", "Up", "Down"};

std::string num(f32 v) {
    return std::format("{:g}", std::round(v * 1000.0f) / 1000.0f);
}
std::string vec(const model::Vec3& v) {
    return std::format("[{},{},{}]", num(v[0]), num(v[1]), num(v[2]));
}
std::string color_hex(const f32 (&c)[4]) {
    const auto b = [](f32 v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
    return std::format("#{:02x}{:02x}{:02x}{:02x}", b(c[0]), b(c[1]), b(c[2]), b(c[3]));
}
ImU32 im_color(u32 rgba) { // the packing is the same
    return rgba;
}

} // namespace

BoxElement* Editor::box_selected(VfEngine& e) {
    auto& list = e.boxes.model.elements;
    if (m_box.selected >= static_cast<i32>(list.size())) {
        m_box.selected = -1;
    }
    return m_box.selected < 0 ? nullptr : &list[static_cast<usize>(m_box.selected)];
}

void Editor::box_set(VfEngine& e, const std::string& fields, bool more) {
    run(e, "box.set",
        std::format("{{\"elements\":[{{\"index\":{},{}}}],\"continue\":{}}}", m_box.selected, fields, more));
}

void Editor::box_paint(VfEngine& e, const std::string& slot, i32 x, i32 y, bool start, bool joined) {
    if (m_box.tool == 3) {
        return;
    }
    const std::string color = m_box.erase ? "none" : color_hex(m_box.color);
    std::string points = std::format("[{},{}]", x, y);
    const bool fill = m_box.tool == 2;
    if (!fill && !start && joined) { // the mouse may skip pixels between two frames
        points = std::format("[{},{}],{}", m_box.last_x, m_box.last_y, points);
    }
    if (start || (!fill && (x != m_box.last_x || y != m_box.last_y || !joined))) {
        run(e, "box.texture.paint",
            std::format("{{\"slot\":{},\"tool\":\"{}\",\"points\":[{}],\"color\":\"{}\",\"continue\":{}}}",
                        jstr(slot), fill ? "fill" : "line", points, color, !start && m_box.painted));
        m_box.painted = true;
    }
    m_box.last_x = x;
    m_box.last_y = y;
}

bool Editor::box_pick_color(VfEngine& e, const std::string& slot, i32 x, i32 y) {
    const blocks::BoxTexture* t = e.boxes.model.texture(slot);
    if (!t || !t->image || x < 0 || y < 0 || x >= t->image->width || y >= t->image->height) {
        return false;
    }
    const u32 c = t->image->at(x, y);
    if (c >> 24 == 0) {
        m_box.erase = true;
        return true;
    }
    m_box.erase = false;
    for (u32 i = 0; i < 4; ++i) {
        m_box.color[i] = static_cast<f32>(c >> (8 * i) & 255) / 255.0f;
    }
    return true;
}

void Editor::box_action(VfEngine& e, Action a) {
    BoxElement* x = box_selected(e);
    switch (a) {
    case Action::BoxEdit:
    case Action::BoxPaint:
    case Action::BoxFill:
    case Action::BoxPick:
        m_box.tool = static_cast<u8>(static_cast<u32>(a) - static_cast<u32>(Action::BoxEdit));
        break;
    case Action::BoxAdd:
        if (run(e, "box.add", R"({"elements":[{"from":[4,0,4],"to":[12,8,12]}]})")) {
            m_box.selected = static_cast<i32>(e.boxes.model.elements.size()) - 1;
            m_box.tool = 0;
        }
        break;
    case Action::BoxDuplicate:
        if (x) {
            std::string faces, when;
            for (u8 d = 0; d < 6; ++d) {
                const BoxFace& f = x->faces[d];
                faces += std::format("{}\"{}\":", d ? "," : "", blocks::kDirName[d]);
                faces += !f.on ? "null"
                               : std::format("{{\"texture\":{},\"uv\":{},\"rotation\":{},\"cull\":{}}}",
                                             jstr(f.texture),
                                             f.has_uv ? std::format("[{},{},{},{}]", num(f.uv[0]),
                                                                    num(f.uv[1]), num(f.uv[2]), num(f.uv[3]))
                                                      : "null",
                                             f.rotation, f.cull);
            }
            for (const blocks::Condition& c : x->when) {
                std::string values;
                for (const std::string& v : c.values) {
                    values += (values.empty() ? "" : ",") + jstr(v);
                }
                when += std::format("{}{}:[{}]", when.empty() ? "" : ",", jstr(c.property), values);
            }
            if (run(e, "box.add",
                    std::format(
                        "{{\"elements\":[{{\"name\":{},\"from\":{},\"to\":{},\"angles\":{},\"origin\":{},"
                        "\"wind\":{},\"faces\":{{{}}},\"when\":{{{}}}}}]}}",
                        jstr(x->name), vec(x->from), vec(x->to), vec(x->angles), vec(x->origin), num(x->wind),
                        faces, when))) {
                m_box.selected = static_cast<i32>(e.boxes.model.elements.size()) - 1;
            }
        }
        break;
    case Action::BoxDelete:
        if (x && run(e, "box.remove", std::format("{{\"indices\":[{}]}}", m_box.selected))) {
            m_box.selected = -1;
        }
        break;
    default:
        break;
    }
}

// The place of the part list: the boxes of the model.
void Editor::box_list(VfEngine& e) {
    if (ImGui::Button(tr("Add Box"), ImVec2(-1, 0))) {
        box_action(e, Action::BoxAdd);
    }
    tip(nullptr, Action::BoxAdd, "box.add");
    for (usize i = 0; i < e.boxes.model.elements.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const BoxElement& x = e.boxes.model.elements[i];
        const bool hidden = !blocks::shown_in(x, e.boxes.state);
        if (hidden) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        }
        if (ImGui::Selectable(x.name.c_str(), m_box.selected == static_cast<i32>(i))) {
            m_box.selected = static_cast<i32>(i);
        }
        if (hidden) {
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
}

void Editor::box_tools(VfEngine& e) {
    for (u32 i = 0; i < std::size(kTools); ++i) {
        if (ImGui::Selectable(std::format("{}##box{}", tr(kTools[i].name), i).c_str(), m_box.tool == i)) {
            m_box.tool = static_cast<u8>(i);
        }
        tip(tr(kTools[i].hint), kTools[i].action);
    }
    ImGui::ColorEdit4(tr("Colour"), m_box.color,
                      ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaPreviewHalf);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Eraser"), &m_box.erase);
    tip(tr("Paints see-through pixels"));
    // The block state to look at, from the conditions of the boxes.
    std::map<std::string, std::set<std::string>> props;
    for (const BoxElement& x : e.boxes.model.elements) {
        for (const blocks::Condition& c : x.when) {
            props[c.property].insert(c.values.begin(), c.values.end());
        }
    }
    if (props.empty()) {
        return;
    }
    ImGui::SeparatorText(tr("Show in the state"));
    std::string state;
    bool changed = false;
    for (auto& [name, values] : props) {
        if (values.contains("true") || values.contains("false")) {
            values.insert({"true", "false"});
        }
        const auto it = std::find_if(e.boxes.state.begin(), e.boxes.state.end(),
                                     [&](const auto& s) { return s.first == name; });
        std::string now = it == e.boxes.state.end() ? "" : it->second;
        if (ImGui::BeginCombo(name.c_str(), now.empty() ? tr("everything") : now.c_str())) {
            if (ImGui::Selectable(tr("everything"), now.empty())) {
                now.clear();
                changed = true;
            }
            for (const std::string& v : values) {
                if (ImGui::Selectable(v.c_str(), v == now)) {
                    now = v;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        if (!now.empty()) {
            state += std::format("{}{}:{}", state.empty() ? "" : ",", jstr(name), jstr(now));
        }
    }
    if (changed) {
        run(e, "box.show", std::format("{{\"state\":{{{}}}}}", state));
    }
}

void Editor::box_properties(VfEngine& e) {
    const BoxElement* x = box_selected(e);
    if (!x) {
        ImGui::TextDisabled("%s", tr("Choose a box in the list or in the viewport"));
        return;
    }
    std::string fields; // one command at the end: it replaces the model `x` points into
    bool more = false;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s", x->name.c_str());
    if (ImGui::InputText(tr("Name"), buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
        fields = std::format("\"name\":{}", jstr(buf));
    }
    const auto drag = [&](const char* label, const char* key, model::Vec3 v, f32 step) {
        const bool changed = ImGui::DragFloat3(label, v.data(), step, 0, 0, "%g");
        if (ImGui::IsItemActivated()) {
            m_box.dragging = false;
        }
        if (changed) {
            for (f32& c : v) {
                c = std::round(c * 100.0f) / 100.0f;
            }
            fields = std::format("\"{}\":{}", key, vec(v));
            more = m_box.dragging; // a drag is one undo step
            m_box.dragging = true;
        }
    };
    drag(tr("From"), "from", x->from, 0.05f);
    drag(tr("To"), "to", x->to, 0.05f);
    ImGui::TextDisabled("%s", tr("in voxels, 1/16 of a block"));
    drag(tr("Rotation"), "angles", x->angles, 0.5f);
    drag(tr("Turns around"), "origin", x->origin, 0.05f);
    if (ImGui::CollapsingHeader(tr("Sides"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (u8 d = 0; d < 6; ++d) {
            const BoxFace& f = x->faces[d];
            const char* key = blocks::kDirName[d];
            ImGui::PushID(d);
            bool on = f.on;
            if (ImGui::Checkbox("##on", &on)) {
                fields = std::format("\"faces\":{{\"{}\":{}}}", key, on ? "{}" : "null");
            }
            tip(tr("This side is drawn"));
            ImGui::SameLine();
            if (ImGui::Selectable(tr(kFaceLabel[d]), m_box.face == d, 0,
                                  ImVec2(ImGui::GetFontSize() * 4, 0))) {
                m_box.face = d;
                m_box.slot = f.texture;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1);
            ImGui::BeginDisabled(!f.on);
            if (ImGui::BeginCombo("##texture", f.texture.c_str())) {
                for (const blocks::BoxTexture& t : e.boxes.model.textures) {
                    if (ImGui::Selectable(t.slot.c_str(), t.slot == f.texture)) {
                        fields = std::format("\"faces\":{{\"{}\":{{\"texture\":{}}}}}", key, jstr(t.slot));
                        m_box.slot = t.slot;
                        m_box.face = d;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        const BoxFace& f = x->faces[m_box.face];
        const char* key = blocks::kDirName[m_box.face];
        ImGui::SeparatorText(tr(kFaceLabel[m_box.face]));
        if (f.on) {
            f32 uv[4];
            blocks::face_uv(*x, m_box.face, uv);
            bool automatic = !f.has_uv;
            const auto uv_json = [&] {
                return std::format("\"faces\":{{\"{}\":{{\"uv\":[{},{},{},{}]}}}}", key, num(uv[0]),
                                   num(uv[1]), num(uv[2]), num(uv[3]));
            };
            if (ImGui::Checkbox(tr("Picture by position"), &automatic)) {
                fields = automatic ? std::format("\"faces\":{{\"{}\":{{\"uv\":null}}}}", key) : uv_json();
            }
            tip(tr("The pattern goes on from box to box. Off: choose the place on the picture yourself"));
            if (!automatic) {
                if (ImGui::DragFloat4("UV", uv, 0.05f, 0, 16, "%g", ImGuiSliderFlags_AlwaysClamp)) {
                    fields = uv_json();
                    more = m_box.dragging;
                    m_box.dragging = true;
                } else if (ImGui::IsItemActivated()) {
                    m_box.dragging = false;
                }
            }
            if (ImGui::BeginCombo(tr("Picture turned"), std::format("{}°", f.rotation).c_str())) {
                for (const i32 r : {0, 90, 180, 270}) {
                    if (ImGui::Selectable(std::format("{}°", r).c_str(), f.rotation == r)) {
                        fields = std::format("\"faces\":{{\"{}\":{{\"rotation\":{}}}}}", key, r);
                    }
                }
                ImGui::EndCombo();
            }
            bool cull = f.cull;
            if (ImGui::Checkbox(tr("Hidden by a neighbour block"), &cull)) {
                fields = std::format("\"faces\":{{\"{}\":{{\"cull\":{}}}}}", key, cull);
            }
        } else {
            ImGui::TextDisabled("%s", tr("This side is not drawn"));
        }
    }
    if (ImGui::CollapsingHeader(tr("In the game"))) {
        std::string when;
        for (const blocks::Condition& c : x->when) {
            for (usize i = 0; i < c.values.size(); ++i) {
                when +=
                    i > 0 ? "|" + c.values[i] : (when.empty() ? "" : ", ") + c.property + "=" + c.values[i];
            }
        }
        std::snprintf(buf, sizeof(buf), "%s", when.c_str());
        if (ImGui::InputText(tr("Only when"), buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
            // "open=true, facing=north|south"
            std::string json, prop, value, values;
            bool in_value = false, ok = true;
            const auto end_value = [&] {
                values += (values.empty() ? "" : ",") + jstr(value);
                ok = ok && !value.empty();
                value.clear();
            };
            for (const char c : std::string(buf) + ",") {
                if (c == ' ') {
                    continue;
                }
                if (c == ',') {
                    if (in_value) {
                        end_value();
                        json += std::format("{}{}:[{}]", json.empty() ? "" : ",", jstr(prop), values);
                    }
                    ok = ok && (in_value || prop.empty());
                    prop.clear();
                    values.clear();
                    in_value = false;
                } else if (c == '=' && !in_value) {
                    in_value = true;
                } else if (c == '|' && in_value) {
                    end_value();
                } else {
                    (in_value ? value : prop) += c;
                }
            }
            if (ok) {
                fields = std::format("\"when\":{{{}}}", json);
            } else {
                notify(tr("Write it like this: open=true, facing=north|south"), true);
            }
        }
        tip(tr("Block state this box is shown in: open=true, facing=north|south. Enter applies"));
        f32 wind = x->wind;
        if (ImGui::SliderFloat(tr("Wind"), &wind, 0, 1, "%.2f")) {
            fields = std::format("\"wind\":{}", num(wind));
            more = m_box.dragging;
            m_box.dragging = true;
        } else if (ImGui::IsItemActivated()) {
            m_box.dragging = false;
        }
    }
    if (!fields.empty()) {
        box_set(e, fields, more);
    }
}

// The place of the palette: the pictures of the model.
void Editor::box_textures(VfEngine& e) {
    const auto& textures = e.boxes.model.textures;
    if (!e.boxes.model.texture(m_box.slot) && !textures.empty()) {
        m_box.slot = textures[0].slot;
    }
    const blocks::BoxTexture* t = e.boxes.model.texture(m_box.slot);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 4);
    if (ImGui::BeginCombo("##slot", t ? t->slot.c_str() : tr("no textures"))) {
        for (const blocks::BoxTexture& x : textures) {
            if (ImGui::Selectable(x.slot.c_str(), &x == t)) {
                m_box.slot = x.slot;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("+")) {
        open_command_form(e, "box.texture.add", "slot", textures.empty() ? "main" : "metal");
    }
    tip(tr("A new picture, or one from a file"), Action::None, "box.texture.add");
    t = e.boxes.model.texture(m_box.slot);
    if (!t || !t->image) {
        ImGui::TextWrapped("%s", t ? tr("The file of this texture is missing") : tr("Add a texture with +"));
        return;
    }
    // The commands below replace the picture: keep this one alive.
    const std::shared_ptr<const model::Image> image = t->image;
    const std::string slot = t->slot;
    std::vector<u32> colors;
    for (const u32 c : image->pixels) {
        if (colors.size() < 24 && c >> 24 != 0 &&
            std::find(colors.begin(), colors.end(), c) == colors.end()) {
            colors.push_back(c);
        }
    }
    const f32 side = ImGui::GetFontSize();
    for (usize i = 0; i < colors.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::ColorButton("##c", ImGui::ColorConvertU32ToFloat4(im_color(colors[i])),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(side, side))) {
            const ImVec4 c = ImGui::ColorConvertU32ToFloat4(im_color(colors[i]));
            m_box.color[0] = c.x;
            m_box.color[1] = c.y;
            m_box.color[2] = c.z;
            m_box.color[3] = c.w;
            m_box.erase = false;
        }
        ImGui::PopID();
        if (i + 1 < colors.size() &&
            ImGui::GetItemRectMax().x + side * 2 < ImGui::GetWindowPos().x + ImGui::GetWindowWidth()) {
            ImGui::SameLine(0, 2);
        }
    }
    const f32 iw = static_cast<f32>(image->width), ih = static_cast<f32>(image->height);
    const f32 zoom = std::max(1.0f, std::floor((ImGui::GetContentRegionAvail().x - 2) / iw));
    const ImVec2 at = ImGui::GetCursorScreenPos(), size(iw * zoom, ih * zoom);
    ImGui::InvisibleButton("##picture", size);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive(),
               pressed = ImGui::IsItemActivated();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(at, {at.x + size.x, at.y + size.y}, true);
    dl->AddRectFilled(at, {at.x + size.x, at.y + size.y}, IM_COL32(70, 70, 76, 255));
    for (i32 y = 0; y < image->height; ++y) { // runs of one colour
        for (i32 x = 0; x < image->width;) {
            const u32 c = image->at(x, y);
            i32 end = x + 1;
            while (end < image->width && image->at(end, y) == c) {
                ++end;
            }
            if (c >> 24 != 0) {
                dl->AddRectFilled(
                    {at.x + static_cast<f32>(x) * zoom, at.y + static_cast<f32>(y) * zoom},
                    {at.x + static_cast<f32>(end) * zoom, at.y + static_cast<f32>(y + 1) * zoom},
                    im_color(c));
            }
            x = end;
        }
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const f32 mx = (mouse.x - at.x) / zoom, my = (mouse.y - at.y) / zoom; // pixels
    const i32 px = static_cast<i32>(std::floor(mx)), py = static_cast<i32>(std::floor(my));
    // Where the sides of the chosen box lie.
    const BoxElement* x = box_selected(e);
    f32 uv[4] = {};
    const bool own = x && x->faces[m_box.face].on && x->faces[m_box.face].texture == slot;
    for (u8 d = 0; x && d < 6; ++d) {
        if (!x->faces[d].on || x->faces[d].texture != slot) {
            continue;
        }
        f32 r[4];
        blocks::face_uv(*x, d, r);
        const ImVec2 a(at.x + r[0] / 16 * size.x, at.y + r[1] / 16 * size.y),
            b(at.x + r[2] / 16 * size.x, at.y + r[3] / 16 * size.y);
        dl->AddRect({std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)},
                    d == m_box.face ? IM_COL32(255, 220, 90, 255) : IM_COL32(255, 255, 255, 90), 0,
                    d == m_box.face ? 2.0f : 1.0f);
        if (d == m_box.face) {
            std::copy(std::begin(r), std::end(r), uv);
            dl->AddCircleFilled(b, 4, IM_COL32(255, 220, 90, 255)); // the corner that resizes
        }
    }
    if (hovered && m_box.tool > 0) {
        dl->AddRect({at.x + static_cast<f32>(px) * zoom, at.y + static_cast<f32>(py) * zoom},
                    {at.x + static_cast<f32>(px + 1) * zoom, at.y + static_cast<f32>(py + 1) * zoom},
                    IM_COL32(255, 255, 255, 220));
        ImGui::SetTooltip("%s  %d, %d", slot.c_str(), px, py);
    }
    dl->PopClipRect();
    if (m_box.tool == 0) { // move or resize the place of the side
        if (pressed) {
            const f32 cx = uv[2] / 16 * iw, cy = uv[3] / 16 * ih;
            m_box.uv_resize = std::abs(mx - cx) * zoom < 8 && std::abs(my - cy) * zoom < 8;
            m_box.uv_drag =
                own && (m_box.uv_resize ||
                        (mx >= std::min(uv[0], uv[2]) / 16 * iw && mx <= std::max(uv[0], uv[2]) / 16 * iw &&
                         my >= std::min(uv[1], uv[3]) / 16 * ih && my <= std::max(uv[1], uv[3]) / 16 * ih));
            m_box.dragging = false;
            m_box.press_x = mx;
            m_box.press_y = my;
            std::copy(std::begin(uv), std::end(uv), m_box.press_uv);
        }
        if (held && m_box.uv_drag && own) {
            f32 dx = std::round(mx - m_box.press_x) * 16 / iw, dy = std::round(my - m_box.press_y) * 16 / ih;
            f32 next[4];
            std::copy(std::begin(m_box.press_uv), std::end(m_box.press_uv), next);
            if (m_box.uv_resize) {
                next[2] = std::clamp(next[2] + dx, 0.0f, 16.0f);
                next[3] = std::clamp(next[3] + dy, 0.0f, 16.0f);
            } else {
                dx = std::clamp(dx, -std::min(next[0], next[2]), 16 - std::max(next[0], next[2]));
                dy = std::clamp(dy, -std::min(next[1], next[3]), 16 - std::max(next[1], next[3]));
                next[0] += dx;
                next[2] += dx;
                next[1] += dy;
                next[3] += dy;
            }
            if (!std::equal(std::begin(next), std::end(next), uv)) {
                box_set(e,
                        std::format("\"faces\":{{\"{}\":{{\"uv\":[{},{},{},{}]}}}}",
                                    blocks::kDirName[m_box.face], num(next[0]), num(next[1]), num(next[2]),
                                    num(next[3])),
                        m_box.dragging);
                m_box.dragging = true;
            }
        }
    } else if (held || pressed) {
        if (m_box.tool == 3 || ImGui::GetIO().KeyCtrl) {
            (void)box_pick_color(e, slot, px, py);
        } else {
            if (pressed) {
                m_box.painted = false;
            }
            box_paint(e, slot, px, py, pressed, true);
        }
    }
}

void Editor::box_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view) {
    m_box.hit = {};
    if (!ev.left) {
        m_box.pull = false;
        m_box.stroke = false;
    }
    Vec3 o, d;
    viewport_ray(e, ev.mouse_x - static_cast<f32>(e.view.rect_x),
                 ev.mouse_y - static_cast<f32>(e.view.rect_y), e.view.rect_w, e.view.rect_h, &o, &d);
    if (m_box.pull) { // a side follows the mouse along its normal
        const BoxElement* x = box_selected(e);
        const Vec3 u = render::normalize(d),
                   w{m_box.pull_at[0] - o.x, m_box.pull_at[1] - o.y, m_box.pull_at[2] - o.z};
        const Vec3 n{m_box.pull_dir[0], m_box.pull_dir[1], m_box.pull_dir[2]};
        const f32 b = render::dot(n, u);
        if (!x || 1 - b * b < 0.02f) {
            return;
        }
        const f32 by = std::round((b * render::dot(u, w) - render::dot(n, w)) / (1 - b * b) * 2) / 2;
        model::Vec3 from = m_box.pull_from, to = m_box.pull_to;
        const IVec3 dir = blocks::kDirVec[m_box.face];
        const usize a = dir.x != 0 ? 0 : dir.y != 0 ? 1 : 2;
        const bool positive = dir.x + dir.y + dir.z > 0;
        const f32 step = positive ? by : -by;
        if (ev.shift) {
            const f32 s = std::clamp(step, blocks::kBoxMin - from[a], blocks::kBoxMax - to[a]);
            from[a] += s;
            to[a] += s;
        } else if (positive) {
            to[a] = std::clamp(to[a] + step, from[a], blocks::kBoxMax);
        } else {
            from[a] = std::clamp(from[a] + step, blocks::kBoxMin, to[a]);
        }
        if (from != x->from || to != x->to) {
            box_set(e, std::format("\"from\":{},\"to\":{}", vec(from), vec(to)), m_box.dragging);
            m_box.dragging = true;
        }
        return;
    }
    if (!over_view) {
        return;
    }
    const BoxHit h = box_pick(e, {o.x, o.y, o.z}, {d.x, d.y, d.z});
    m_box.hit = h;
    if (!ev.left || ev.alt || (!ev.left_pressed && !m_box.stroke)) {
        return;
    }
    if (m_box.tool == 0) {
        m_box.selected = h.hit ? static_cast<i32>(h.element) : -1;
        if (h.hit) {
            const BoxElement& x = e.boxes.model.elements[h.element];
            const Vec3 p = o + render::normalize(d) * h.t;
            const IVec3 n = blocks::kDirVec[h.face];
            m_box.face = h.face;
            m_box.slot = x.faces[h.face].texture;
            m_box.pull = true;
            m_box.dragging = false;
            m_box.pull_at = {p.x, p.y, p.z};
            m_box.pull_dir = blocks::element_matrix(x).vector(
                {static_cast<f32>(n.x), static_cast<f32>(n.y), static_cast<f32>(n.z)});
            m_box.pull_from = x.from;
            m_box.pull_to = x.to;
        }
        return;
    }
    if (ev.left_pressed) {
        m_box.stroke = true;
        m_box.painted = false;
        if (h.hit && !h.has_pixel) {
            notify(tr("This side has no picture: add a texture with +"), true);
        }
    }
    if (!h.has_pixel) {
        m_box.stroke_element = -1;
        return;
    }
    const std::string slot = e.boxes.model.elements[h.element].faces[h.face].texture;
    m_box.slot = slot;
    if (m_box.tool == 3 || ev.ctrl) {
        (void)box_pick_color(e, slot, h.x, h.y);
        return;
    }
    const i32 where = static_cast<i32>(h.element * 6 + h.face);
    box_paint(e, slot, h.x, h.y, ev.left_pressed, m_box.stroke_element == where);
    m_box.stroke_element = where;
}

void Editor::box_overlay(VfEngine& e) {
    if (e.view.rect_w == 0) {
        return;
    }
    const ViewProjector proj = viewport_projector(e, e.view.rect_w, e.view.rect_h);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const ImVec2 lo{vp->Pos.x + static_cast<f32>(e.view.rect_x) / scale.x,
                    vp->Pos.y + static_cast<f32>(e.view.rect_y) / scale.y};
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(lo, {lo.x + static_cast<f32>(e.view.rect_w) / scale.x,
                          lo.y + static_cast<f32>(e.view.rect_h) / scale.y});
    const auto line = [&](const model::Vec3& a, const model::Vec3& b, ImU32 color, f32 width) {
        f32 ax = 0, ay = 0, bx = 0, by = 0;
        if (proj.project({a[0] + kBoxShift[0], a[1] + kBoxShift[1], a[2] + kBoxShift[2]}, &ax, &ay) &&
            proj.project({b[0] + kBoxShift[0], b[1] + kBoxShift[1], b[2] + kBoxShift[2]}, &bx, &by)) {
            dl->AddLine({lo.x + ax / scale.x, lo.y + ay / scale.y},
                        {lo.x + bx / scale.x, lo.y + by / scale.y}, color, width);
        }
    };
    const auto box = [&](const model::Vec3& a, const model::Vec3& b, const model::Affine& m, ImU32 color,
                         f32 width) {
        for (u32 i = 0; i < 8; ++i) {
            for (u32 axis = 0; axis < 3; ++axis) {
                if ((i >> axis & 1) == 0) {
                    const auto at = [&](u32 bits) {
                        return m.point(
                            {bits & 1 ? b[0] : a[0], bits & 2 ? b[1] : a[1], bits & 4 ? b[2] : a[2]});
                    };
                    line(at(i), at(i | 1u << axis), color, width);
                }
            }
        }
    };
    box({0, 0, 0}, {16, 16, 16}, {}, IM_COL32(160, 170, 190, 80), 1); // the block
    line({8, 0, 0}, {8, 0, -4}, IM_COL32(120, 180, 255, 200), 2);     // north
    if (const BoxElement* x = box_selected(e)) {
        box(x->from, x->to, blocks::element_matrix(*x), IM_COL32(255, 220, 90, 255), 2);
    }
    if (m_box.hit.hit && m_box.hit.element < e.boxes.model.elements.size()) {
        const BoxElement& x = e.boxes.model.elements[m_box.hit.element];
        const blocks::FaceFrame f = blocks::face_frame(x, m_box.hit.face);
        const model::Affine m = blocks::element_matrix(x);
        model::Vec3 c[4] = {f.corner, f.corner, f.corner, f.corner};
        for (usize a = 0; a < 3; ++a) {
            c[1][a] += f.right[a];
            c[2][a] += f.right[a] + f.down[a];
            c[3][a] += f.down[a];
        }
        for (u32 i = 0; i < 4; ++i) {
            line(m.point(c[i]), m.point(c[(i + 1) % 4]), IM_COL32(120, 230, 130, 220), 1.5f);
        }
    }
    dl->PopClipRect();
}

std::string Editor::box_hint(const VfEngine& e) const {
    std::string out = tr(kTools[m_box.tool].hint);
    if (m_box.hit.hit && m_box.hit.element < e.boxes.model.elements.size()) {
        const BoxElement& x = e.boxes.model.elements[m_box.hit.element];
        std::string at = std::format("{}, {}", x.name, tr(kFaceLabel[m_box.hit.face]));
        if (m_box.hit.has_pixel) {
            at += std::format(", {} [{}, {}]", x.faces[m_box.hit.face].texture, m_box.hit.x, m_box.hit.y);
        }
        out = at + "  |  " + out;
    }
    return out;
}

void Editor::save_box(VfEngine& e, bool save_as) {
    static constexpr platform::FileFilter kFilter[] = {{"Block model (*.toml)", "toml"}};
    if (save_as || e.boxes.path.empty()) {
        const std::string name = e.boxes.path.empty() ? e.boxes.model.name + ".toml" : e.boxes.path;
        platform::window_file_dialog(m_window, kDialogSaveBox, true, kFilter, 1, name.c_str());
    } else if (run(e, "box.save", "{}")) {
        notify(std::format("{} {}", tr("Saved"), e.boxes.path), false);
    }
}

} // namespace vf::editor
