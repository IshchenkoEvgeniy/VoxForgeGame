// The panel of the board (board_page.cpp): the chosen card or the group as a form, and the list of mistakes.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "editor/page.h"
#include "wiki/wiki.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <tuple>

namespace vf::editor {
namespace {

using board::Field;
using board::Kind;
using board::Row;

constexpr ImU32 kBad = IM_COL32(240, 90, 80, 255), kDraft = IM_COL32(245, 180, 60, 255);

struct Value {
    std::string id;
    i32 count = 1;
};

std::vector<Value> values(const Field& f, const Row& r) {
    std::vector<Value> out;
    const std::vector<std::string>& v = r.all(f.id);
    for (usize i = 0; i < v.size(); ++i) {
        out.push_back({v[i], f.count.empty() ? 1 : std::max(1, static_cast<i32>(r.number(f.count, i)))});
    }
    return out;
}

// ,"fields":{"get":{"stick":4}}
std::string field_json(const Field& f, const std::vector<Value>& list) {
    std::string out;
    for (const Value& v : list) {
        out += out.empty() ? "" : ",";
        out += jstr(v.id) + (f.count.empty() ? std::string() : std::format(":{}", v.count));
    }
    return std::format(",\"fields\":{{{}:{}{}{}}}", jstr(f.id), f.count.empty() ? "[" : "{", out,
                       f.count.empty() ? "]" : "}");
}

std::string in_words(const char* what, const std::string& about) {
    return board::Problem{{}, what, about}.text();
}

} // namespace

void Editor::board_problems(VfEngine& e) {
    ImGui::SeparatorText(tr("All mistakes in one list"));
    std::string go;
    for (usize i = 0; i < e.board.problems.size(); ++i) {
        const board::Problem& p = e.board.problems[i];
        const Row* r = e.board.content.find(p.row);
        ImGui::PushID(static_cast<int>(i));
        if (r && ImGui::Selectable(r->get(e.board.setup.row.title).c_str())) {
            go = r->id;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, kBad);
        ImGui::TextWrapped("%s", in_words(tr(p.what.c_str()), p.about).c_str());
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    if (!go.empty()) {
        e.board.focus = "row/" + go;
    }
}

// A picture chosen from the encyclopedia; `change` gets the field for board.set.
bool Editor::board_icon(VfEngine& e, const std::string& icon, std::string* change) {
    const std::string& section = e.board.setup.icons;
    const f32 h = ImGui::GetFrameHeight();
    if (const wiki::Row* row = icon.empty() ? nullptr : board::entry_of(e.wiki.index, section, icon)) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        wiki_picture(e, *row, at.x, at.y, h);
        ImGui::Dummy({h, h});
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(row->title.c_str());
        ImGui::SameLine();
    }
    std::string key;
    if (!wiki_pick(e, "##icon", section, &key)) {
        return false;
    }
    *change = ",\"icon\":" + jstr(key.substr(key.find('/') + 1));
    return true;
}

// One field of a card. At most one change per frame.
bool Editor::board_field(VfEngine& e, const Field& f, const Row& r, std::string* change, std::string* go) {
    std::vector<Value> list = values(f, r);
    const f32 h = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    std::string text;
    bool changed = false;
    ImGui::PushID(f.id.c_str());
    if (f.kind == Kind::Flag) {
        bool on = r.flag(f.id);
        changed = ImGui::Checkbox(f.title.c_str(), &on);
        if (changed) {
            *change = std::format(",\"fields\":{{{}:{}}}", jstr(f.id), on);
        }
        ImGui::PopID();
        return changed;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(f.title.c_str());
    if (f.kind == Kind::Text || f.kind == Kind::Number) {
        ImGui::SameLine(ImGui::GetFontSize() * 10);
        ImGui::SetNextItemWidth(-1);
        if (f.kind == Kind::Text) {
            changed = text_field("##text", list.empty() ? std::string() : list[0].id, 400, &text);
            *change = changed ? field_json(f, {{text}}) : *change;
        } else {
            f64 v = static_cast<f64>(r.number(f.id));
            ImGui::InputDouble("##number", &v, 0, 0, "%g");
            changed = ImGui::IsItemDeactivatedAfterEdit();
            *change = changed ? std::format(",\"fields\":{{{}:{}}}", jstr(f.id), v) : *change;
        }
        ImGui::PopID();
        return changed;
    }
    const wiki::Section* section = nullptr;
    const wiki::Field* named = nullptr; // how people read a value
    if (f.kind == Kind::Value) {
        const usize slash = f.to.find('/');
        section = e.wiki.wiki.find_section(f.to.substr(0, slash));
        named = section && slash != std::string::npos ? section->find(f.to.substr(slash + 1)) : nullptr;
    }
    const auto title_of = [&](const std::string& id) {
        const auto it = named ? named->names.find(id) : decltype(named->names.find(id)){};
        return named && it != named->names.end() ? it->second : id;
    };
    for (usize i = 0; i < list.size() && !changed; ++i) {
        ImGui::PushID(static_cast<int>(i));
        const wiki::Row* row =
            f.kind == Kind::Link ? board::entry_of(e.wiki.index, f.to, list[i].id) : nullptr;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (row) {
            wiki_picture(e, *row, at.x, at.y, h);
        }
        ImGui::Dummy({h, h});
        ImGui::SameLine();
        const f32 tail = h + gap + (f.count.empty() ? 0 : ImGui::GetFontSize() * 6 + gap);
        const f32 width = std::max(20.0f, ImGui::GetContentRegionAvail().x - tail - gap);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
        if (ImGui::Button((row ? row->title : title_of(list[i].id)).c_str(), {width, 0}) && row) {
            *go = row->key();
        }
        ImGui::PopStyleVar();
        if (!f.count.empty()) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
            i32 n = list[i].count;
            ImGui::InputInt("##count", &n, 1, 10);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                list[i].count = std::clamp(n, 1, 1'000'000);
                changed = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("x", {h, 0})) {
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
        }
        ImGui::PopID();
    }
    if (!changed && list.size() < f.most) {
        std::string id;
        if (f.kind == Kind::Link) {
            std::string key;
            id = wiki_pick(e, "##add", f.to, &key) ? key.substr(key.find('/') + 1) : std::string();
        } else {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##add", tr("Add..."))) {
                for (const std::string& v : board::values_of(e.wiki.index, f.to)) {
                    if (ImGui::Selectable(std::format("{}##{}", title_of(v), v).c_str())) {
                        id = v;
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (!id.empty() &&
            std::none_of(list.begin(), list.end(), [&](const Value& v) { return v.id == id; })) {
            list.push_back({id, 1});
            changed = true;
        }
    }
    ImGui::PopID();
    if (changed) {
        *change = field_json(f, list);
    }
    return changed;
}

void Editor::board_row(VfEngine& e, const Row& r) {
    BoardUi& u = m_board;
    const board::Setup& s = e.board.setup;
    const board::Keys& k = s.row;
    std::string text, change; // fields for board.set
    std::string command, params, go, entry;
    ImGui::PushID(r.id.c_str());
    for (const board::Problem& p : e.board.problems) {
        if (p.row == r.id) {
            ImGui::PushStyleColor(ImGuiCol_Text, kBad);
            ImGui::TextWrapped("%s", in_words(tr(p.what.c_str()), p.about).c_str());
            ImGui::PopStyleColor();
        }
    }
    if (!k.draft.empty() && r.flag(k.draft)) {
        ImGui::PushStyleColor(ImGuiCol_Text, kDraft);
        ImGui::TextWrapped("%s", tr("Draft: it is not in the game yet"));
        ImGui::PopStyleColor();
        if (ImGui::Button(tr("Accept"))) {
            command = "board.accept";
            params = std::format("{{\"rows\":[{}]}}", jstr(r.id));
        }
        tip(nullptr, Action::None, "board.accept");
    }
    ImGui::SetNextItemWidth(-1);
    if (u.edit_title && !u.select) { // not in the panel of the card before it
        ImGui::SetKeyboardFocusHere();
        u.edit_title = false;
    }
    if (text_field("##title", r.get(k.title), 400, &text)) {
        change = ",\"title\":" + jstr(text);
    }
    if (!k.text.empty() && text_field("##about", r.get(k.text), 4000, &text, 4)) {
        change = ",\"text\":" + jstr(text);
    }
    if (!k.icon.empty() && !s.icons.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Picture"));
        ImGui::SameLine();
        (void)board_icon(e, r.get(k.icon), &change);
    }
    const std::tuple<const char*, const char*, const std::string*> flags[] = {
        {"any", "Any one before it is enough", &k.any},
        {"optional", "Optional", &k.optional},
        {"hidden", "Hidden until it opens", &k.hidden}};
    for (const auto& [name, label, key] : flags) {
        if (key->empty() || (key == &k.any && r.all(k.after).size() < 2 && !r.flag(k.any))) {
            continue;
        }
        bool on = r.flag(*key);
        if (ImGui::Checkbox(tr(label), &on)) {
            change = std::format(",\"{}\":{}", name, on);
        }
    }
    std::string part;
    for (const Field& f : s.fields) {
        if (f.part != part && !f.part.empty()) {
            ImGui::SeparatorText(f.part.c_str());
            part = f.part;
        }
        (void)board_field(e, f, r, &change, &entry);
    }

    ImGui::SeparatorText(tr("Links"));
    for (const std::string& id : r.all(k.after)) {
        const Row* o = e.board.content.find(id);
        ImGui::PushID(id.c_str());
        if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
            change = ",\"remove_after\":[" + jstr(id) + "]";
        }
        ImGui::SameLine();
        if (ImGui::Selectable(std::format("{}: {}", tr("After"), o ? o->get(k.title) : id).c_str()) && o) {
            go = id;
        }
        ImGui::PopID();
    }
    for (const Row& o : e.board.content.rows) {
        const std::vector<std::string>& a = o.all(k.after);
        if (std::find(a.begin(), a.end(), r.id) != a.end() &&
            ImGui::Selectable(std::format("{}: {}##{}", tr("Opens"), o.get(k.title), o.id).c_str())) {
            go = o.id;
        }
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##after", tr("Comes after..."))) {
        for (const bool here : {true, false}) {
            for (const Row& o : e.board.content.rows) {
                const std::vector<std::string>& a = r.all(k.after);
                if (o.id == r.id || (o.get(k.group) == r.get(k.group)) != here ||
                    std::find(a.begin(), a.end(), o.id) != a.end()) {
                    continue;
                }
                const Row* g = e.board.content.find_group(o.get(k.group));
                const std::string where = here || !g ? std::string() : g->get(s.group.title) + ": ";
                if (ImGui::Selectable(std::format("{}{}##{}", where, o.get(k.title), o.id).c_str())) {
                    change = ",\"add_after\":[" + jstr(o.id) + "]";
                }
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##group", tr("In another group"))) {
        for (const Row& g : e.board.content.groups) {
            if (g.id != r.get(k.group) &&
                ImGui::Selectable(std::format("{}##{}", g.get(s.group.title), g.id).c_str())) {
                change = ",\"group\":" + jstr(g.id);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("id");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (text_field("##id", r.id, 60, &text) && !text.empty()) {
        change = ",\"rename\":" + jstr(text);
        go = text;
    }
    tip(tr("Another id: a game may lose what players have done here"));
    ImGui::Spacing();
    if (ImGui::Button(tr("Delete Card"))) {
        command = "board.remove";
        params = std::format("{{\"rows\":[{}]}}", jstr(r.id));
    }
    tip(tr("With its arrows. Ctrl+Z brings it back"), Action::BoardDelete, "board.remove");
    if (!k.draft.empty() && !r.flag(k.draft)) {
        ImGui::SameLine();
        if (ImGui::Button(tr("Make it a draft"))) {
            change = ",\"draft\":true";
        }
        tip(tr("It leaves the game until it is accepted"), Action::None, "board.set");
    }
    ImGui::PopID();

    // `r` is gone after a command.
    if (!entry.empty()) {
        run(e, "wiki.show", std::format("{{\"entry\":{}}}", jstr(entry)));
        return;
    }
    if (!change.empty()) {
        if (!run(e, "board.set", std::format("{{\"rows\":[{{\"id\":{}{}}}]}}", jstr(r.id), change))) {
            return;
        }
    } else if (!command.empty()) {
        run(e, command, params);
    }
    if (const Row* to = go.empty() ? nullptr : e.board.content.find(go)) {
        if (to->get(k.group) == u.group) {
            board_go(go);
        } else {
            e.board.focus = "row/" + go;
        }
    }
}

void Editor::board_group(VfEngine& e, const Row& g) {
    const board::Keys& k = e.board.setup.group;
    std::string text, change;
    bool gone = false;
    ImGui::PushID(g.id.c_str());
    if (m_board.edit_title && !m_board.select) {
        ImGui::SetKeyboardFocusHere();
        m_board.edit_title = false;
    }
    ImGui::SetNextItemWidth(-1);
    if (text_field("##title", g.get(k.title), 400, &text)) {
        change = ",\"title\":" + jstr(text);
    }
    if (!k.text.empty() && text_field("##about", g.get(k.text), 4000, &text, 4)) {
        change = ",\"text\":" + jstr(text);
    }
    if (!k.icon.empty() && !e.board.setup.icons.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Picture"));
        ImGui::SameLine();
        (void)board_icon(e, g.get(k.icon), &change);
    }
    if (!k.heading.empty() && text_field(tr("Heading"), g.get(k.heading), 200, &text)) {
        change = ",\"heading\":" + jstr(text);
    }
    if (!k.order.empty()) {
        i32 order = static_cast<i32>(g.number(k.order));
        ImGui::InputInt(tr("Order"), &order);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            change = std::format(",\"order\":{}", order);
        }
    }
    ImGui::TextDisabled("id: %s", g.id.c_str());
    ImGui::Spacing();
    if (ImGui::Button(tr("Delete the Group"))) {
        gone = true;
    }
    tip(tr("With all its cards. Ctrl+Z brings it back"), Action::None, "board.remove");
    ImGui::PopID();
    if (gone) {
        run(e, "board.remove", std::format("{{\"groups\":[{}]}}", jstr(g.id)));
    } else if (!change.empty()) {
        run(e, "board.set", std::format("{{\"groups\":[{{\"id\":{}{}}}]}}", jstr(g.id), change));
    }
}

} // namespace vf::editor
