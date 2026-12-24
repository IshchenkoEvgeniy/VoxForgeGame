// The right side of the Encyclopedia page (ADR-090): an entry to read or as a form, and a section.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "editor/wiki_ui.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <imgui.h>

namespace vf::editor {
namespace {

using wiki::Row;
using wiki::Status;

constexpr usize kMaxPicks = 60; // entries offered at once by a picker
constexpr const char* kKinds[wiki::kKindCount] = {"Text", "Number", "Link", "Grid"};

std::string joined(const std::vector<std::string>& list) {
    std::string s;
    for (const std::string& v : list) {
        s += (s.empty() ? "" : ", ") + v;
    }
    return s;
}

std::string json_list(const std::vector<std::string>& list) {
    std::string s;
    for (const std::string& v : list) {
        s += (s.empty() ? "" : ",") + jstr(v);
    }
    return "[" + s + "]";
}

std::string section_fields(const std::vector<wiki::Field>& fields) {
    std::string s;
    for (const wiki::Field& f : fields) {
        s += std::format("{}{{\"id\":{},\"title\":{},\"kind\":\"{}\"", s.empty() ? "" : ",", jstr(f.id),
                         jstr(f.title), wiki::kind_name(f.kind));
        s += f.to.empty() ? std::string() : ",\"to\":" + jstr(f.to);
        s += f.key.empty() ? std::string() : ",\"key\":" + jstr(f.key);
        s += f.optional ? ",\"optional\":true" : "";
        s += f.back.empty() ? std::string() : ",\"back\":" + jstr(f.back);
        s += f.filter ? ",\"filter\":true" : "";
        std::string names;
        for (const auto& [value, name] : f.names) {
            names += (names.empty() ? "" : ",") + jstr(value) + ":" + jstr(name);
        }
        s += names.empty() ? std::string() : ",\"names\":{" + names + "}";
        s += "}";
    }
    return "[" + s + "]";
}

std::vector<std::string> without(std::vector<std::string> list, const std::string& v) {
    std::erase(list, v);
    return list;
}

std::string section_groups(const std::vector<wiki::Group>& groups) {
    std::string s;
    for (const wiki::Group& g : groups) {
        s += std::format("{}{{\"id\":{},\"title\":{},\"match\":{}}}", s.empty() ? "" : ",", jstr(g.id),
                         jstr(g.title), json_list(g.match));
    }
    return "[" + s + "]";
}

std::vector<std::string> split(const std::string& s) { // "a, b" as people write it
    std::vector<std::string> out;
    std::string one;
    for (const char c : s + ",") {
        if (c != ',' && c != ' ') {
            one += c;
        } else if (!one.empty()) {
            out.push_back(std::move(one));
            one.clear();
        }
    }
    return out;
}

} // namespace

// A list with a search over the entries of a section (empty: of all). True when one is chosen.
bool Editor::wiki_pick(VfEngine& e, const char* label, std::string_view section, std::string* key) {
    WikiUi& u = m_wiki;
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::BeginCombo(label, tr("Add..."))) {
        return false;
    }
    if (ImGui::IsWindowAppearing()) {
        u.pick[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##pick", tr("Search"), u.pick, sizeof(u.pick));
    const std::string wanted = wiki::lower(u.pick);
    bool chosen = false;
    usize n = 0;
    for (const Row& row : e.wiki.index.rows) {
        if ((!section.empty() && row.section->id != section) ||
            (!wanted.empty() && wiki::lower(row.title).find(wanted) == std::string::npos &&
             wiki::lower(row.id).find(wanted) == std::string::npos)) {
            continue;
        }
        if (++n > kMaxPicks) {
            ImGui::TextDisabled("%s", tr("There are more: type a part of the name"));
            break;
        }
        const std::string text =
            section.empty() ? std::format("{}: {}", row.section->title, row.title) : row.title;
        if (ImGui::Selectable(std::format("{}##{}", text, row.key()).c_str())) {
            *key = row.key();
            chosen = true;
        }
    }
    ImGui::EndCombo();
    return chosen;
}

// A small picture with a title that goes to an entry; the next one stands beside it while there is room.
bool Editor::wiki_chip(VfEngine& e, const Row& row, const std::string& note) {
    const f32 em = ImGui::GetFontSize(), h = em * 1.9f, pad = em * 0.45f;
    const std::string text = note.empty() ? row.title : row.title + " " + note;
    const f32 room = ImGui::GetContentRegionAvail().x;
    const f32 width = h + pad * 2 + ImGui::CalcTextSize(text.c_str()).x;
    ImGui::PushID(row.key().c_str());
    const f32 last = ImGui::GetItemRectMax().x, line = ImGui::GetCursorScreenPos().x + room;
    if (m_wiki.chips++ != 0 && last + em * 0.3f + width < line) {
        ImGui::SameLine(0, em * 0.3f);
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const f32 w = std::min(width, std::max(h, room));
    const bool pressed = ImGui::InvisibleButton("##chip", {w, h});
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, {at.x + w, at.y + h},
                      ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button),
                      em * 0.3f);
    if (ImGui::IsItemVisible()) {
        wiki_picture(e, row, at.x + em * 0.15f, at.y + em * 0.15f, h - em * 0.3f);
    }
    const ImVec4 clip(at.x, at.y, at.x + w, at.y + h);
    dl->AddText(ImGui::GetFont(), em, {at.x + h + pad * 0.6f, at.y + (h - em) / 2},
                ImGui::GetColorU32(ImGuiCol_Text), text.c_str(), nullptr, 0, &clip);
    ImGui::PopID();
    if (pressed) {
        wiki_go({row.section->id, {}, row.key()});
    }
    return pressed;
}

// Rows of cells: what lies where, as on the workbench.
void Editor::wiki_grid(VfEngine& e, const Row& row, const std::vector<std::string>& cells) {
    const wiki::Index& x = e.wiki.index;
    const wiki::Field* named = nullptr;
    for (const wiki::Field& f : row.section->fields) {
        if (!named && f.kind == wiki::Kind::Link && f.id != row.section->inside) {
            named = &f;
        }
    }
    const std::vector<std::string> things = named ? row.values(*named) : std::vector<std::string>();
    const f32 size = std::round(ImGui::GetFontSize() * 1.9f), gap = 3;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    usize width = 0;
    for (usize j = 0; j < cells.size(); ++j) {
        width = std::max(width, cells[j].size());
        for (usize i = 0; i < cells[j].size(); ++i) {
            const char c = cells[j][i];
            const ImVec2 p(at.x + static_cast<f32>(i) * (size + gap),
                           at.y + static_cast<f32>(j) * (size + gap));
            const bool empty = c == '.' || c == ' ';
            const ImVec2 q(p.x + size, p.y + size);
            dl->AddRectFilled(p, q, ImGui::GetColorU32(ImGuiCol_FrameBg, empty ? 0.4f : 1.0f), 3);
            const usize n = c >= '1' && c <= '9' ? static_cast<usize>(c - '1') : things.size();
            if (const Row* thing = n < things.size() ? x.follow(e.wiki.wiki, *named, things[n]) : nullptr) {
                wiki_picture(e, *thing, p.x + 2, p.y + 2, size - 4);
            } else if (!empty) {
                const f32 in = size * 0.28f;
                dl->AddRectFilled({p.x + in, p.y + in}, {q.x - in, q.y - in},
                                  ImGui::GetColorU32(ImGuiCol_TextDisabled), 3);
            }
        }
    }
    ImGui::Dummy({static_cast<f32>(width) * (size + gap), static_cast<f32>(cells.size()) * (size + gap)});
}

// The entry as a page to read: only what there is to say about it.
void Editor::wiki_read(VfEngine& e, const Row& row) {
    WikiUi& u = m_wiki;
    const WikiRuntime& r = e.wiki;
    const wiki::Index& x = r.index;
    const std::string key = row.key();
    const f32 em = ImGui::GetFontSize();
    std::string card;
    ImGui::PushID(key.c_str());
    if (ImGui::Button(tr("Edit"))) {
        u.edit = true;
    }
    tip(tr("Its text, fields and links"), Action::None, "wiki.set");
    ImGui::SameLine(0, 0);
    ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight());
    if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
        wiki_go({u.at.section, u.at.group, {}});
    }
    tip(tr("Close"));
    const f32 size = std::min(em * 9, ImGui::GetContentRegionAvail().x * 0.4f);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    if (wiki_picture_slot(e, row, 0) != -1) {
        wiki_picture(e, row, corner.x, corner.y, size);
        ImGui::Dummy({size, size});
        ImGui::SameLine(0, em * 0.8f);
    }
    ImGui::BeginGroup();
    heading(row.title.c_str(), 1.5f);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(wiki_look(row.status).fill), "%s",
                       tr(wiki_look(row.status).label));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped(
        "%s",
        (row.section->title +
         (row.group < 0 ? std::string() : " · " + row.section->groups[static_cast<usize>(row.group)].title))
            .c_str());
    if (row.data && row.data->variants > 1) {
        ImGui::TextWrapped("%s: %u", tr("Variants"), row.data->variants);
    }
    ImGui::PopStyleColor();
    ImGui::EndGroup();
    if (row.whole >= 0) {
        u.chips = 0;
        ImGui::TextDisabled("%s", tr("Part of"));
        wiki_chip(e, x.whole(row));
    }
    ImGui::Spacing();
    if (row.text().empty() && !row.data && row.parts.empty()) {
        ImGui::TextDisabled("%s", tr("There is no description yet"));
    } else if (!row.text().empty()) {
        ImGui::TextWrapped("%s", std::string(row.text()).c_str());
    }

    // Links by what they mean; of a whole, those of its parts too.
    const u32 self = static_cast<u32>(&row - x.rows.data());
    const auto mine = [&](u32 i) {
        return i == self || std::find(row.parts.begin(), row.parts.end(), i) != row.parts.end();
    };
    using Rows = std::vector<const Row*>;
    std::vector<std::pair<std::string, Rows>> named;
    const auto name = [&](const std::string& title, const Row& to) {
        auto it = std::find_if(named.begin(), named.end(), [&](const auto& n) { return n.first == title; });
        it = it == named.end() ? named.insert(it, {title, {}}) : it;
        if (std::find(it->second.begin(), it->second.end(), &to) == it->second.end()) {
            it->second.push_back(&to);
        }
    };
    const auto told = [&](const std::string& title) { // the name of a line, its values beside it
        ImGui::TextDisabled("%s", title.c_str());
    };
    bool lines = false;
    for (const wiki::Field& f : row.section->fields) {
        if (f.kind == wiki::Kind::Link) {
            for (const wiki::Link& l : x.links) {
                if (l.field == &f && mine(l.from)) {
                    name(f.title, x.rows[l.to]);
                }
            }
            continue;
        }
        std::vector<std::string> values = row.values(f);
        for (std::string& v : values) {
            const auto known = f.names.find(v);
            v = known == f.names.end() ? v : known->second;
        }
        if (!values.empty()) {
            if (!lines) {
                ImGui::Spacing();
            }
            lines = true;
            const f32 left = ImGui::GetCursorPosX();
            told(f.title);
            ImGui::SameLine(left + std::min(em * 11, ImGui::GetContentRegionAvail().x * 0.45f));
            ImGui::TextWrapped("%s", joined(values).c_str());
        }
    }
    std::vector<const Row*> inside; // entries of other sections that are shown here
    for (const wiki::Link& l : x.links) {
        const Row &from = x.rows[l.from], &to = x.rows[l.to];
        if (!l.field) {
            if (mine(l.from) != mine(l.to)) {
                name(tr("See also"), mine(l.from) ? to : from);
            }
        } else if (mine(l.to) && !mine(l.from)) {
            const std::string title =
                l.field->back.empty() ? from.section->title + " · " + l.field->title : l.field->back;
            if (!wiki_hidden(from)) {
                name(title, from);
            } else if (l.field->id == from.section->inside) {
                if (l.to == self) { // those of the parts are in the parts
                    inside.push_back(&from);
                }
            } else { // what the recipe makes, not the recipe
                for (const wiki::Link& makes : x.links) {
                    if (makes.from == l.from && makes.field && makes.field->id == from.section->inside) {
                        name(title, x.rows[makes.to]);
                    }
                }
            }
        }
    }
    for (const Row* in : inside) {
        ImGui::PushID(in);
        ImGui::SeparatorText(in->section->title.c_str());
        for (const wiki::Field& f : in->section->fields) {
            std::vector<std::string> values = in->values(f);
            if (f.id == in->section->inside || values.empty()) {
                continue;
            }
            const f32 left = ImGui::GetCursorPosX();
            ImGui::AlignTextToFramePadding();
            told(f.title);
            ImGui::SameLine(left + std::min(em * 9, ImGui::GetContentRegionAvail().x * 0.4f));
            ImGui::BeginGroup();
            if (f.kind == wiki::Kind::Grid) {
                wiki_grid(e, *in, values);
                ImGui::EndGroup();
                continue;
            }
            u.chips = 0;
            std::string text;
            std::vector<std::pair<const Row*, u32>> to; // and how many times
            for (const std::string& v : values) {
                const Row* goes = f.kind == wiki::Kind::Link ? x.follow(r.wiki, f, v) : nullptr;
                const auto known = f.names.find(v);
                auto it = std::find_if(to.begin(), to.end(), [&](const auto& t) { return t.first == goes; });
                if (!goes) {
                    text += (text.empty() ? "" : ", ") + (known == f.names.end() ? v : known->second);
                } else if (it != to.end()) {
                    ++it->second;
                } else {
                    to.emplace_back(goes, 1);
                }
            }
            for (const auto& [goes, n] : to) {
                wiki_chip(e, *goes, n > 1 ? std::format("x{}", n) : std::string());
            }
            if (!text.empty()) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextWrapped("%s", text.c_str());
            }
            ImGui::EndGroup();
        }
        ImGui::PopID();
    }
    if (!row.parts.empty()) {
        ImGui::SeparatorText(tr("Consists of"));
        u.chips = 0;
        for (const u32 i : row.parts) {
            wiki_chip(e, x.rows[i]);
        }
    }
    for (const auto& [title, rows] : named) {
        ImGui::SeparatorText(title.c_str());
        ImGui::PushID(title.c_str());
        u.chips = 0;
        for (const Row* to : rows) {
            wiki_chip(e, *to);
        }
        ImGui::PopID();
    }
    if (row.entry && !row.entry->cards.empty()) {
        ImGui::SeparatorText(tr("In the plan"));
        for (const std::string& id : row.entry->cards) {
            const plan::Card* c = r.plan.find(id);
            const std::string text =
                c ? c->title +
                        (c->status == plan::Status::Done ? std::string(" · ") + tr("Done") : std::string())
                  : id + " (?)";
            if (ImGui::Selectable(std::format("{}##{}", text, id).c_str()) && c) {
                card = id;
            }
        }
    }
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped(
        "%s", (row.data ? std::format("{}  ·  {}:{}", key, row.data->file, row.data->line) : key).c_str());
    ImGui::PopStyleColor();
    ImGui::PopID();
    if (!card.empty() && (e.plan.path == r.plan_path ||
                          run(e, "plan.open", std::format("{{\"path\":{}}}", jstr(r.plan_path))))) {
        run(e, "plan.show", std::format("{{\"card\":{}}}", jstr(card)));
    }
}

void Editor::wiki_edit(VfEngine& e, const Row& row) {
    WikiUi& u = m_wiki;
    const WikiRuntime& r = e.wiki;
    const std::string key = row.key();
    std::string change, text, command, params, go; // `change`: fields of the entry, each after a comma
    ImGui::PushID(key.c_str());
    if (ImGui::Button(tr("Done"))) {
        u.edit = false;
    }
    tip(tr("Everything is written already: back to reading"));
    const f32 size = ImGui::GetTextLineHeight() * 4.5f, gap = ImGui::GetStyle().ItemSpacing.x;
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    wiki_picture(e, row, corner.x, corner.y, size);
    ImGui::Dummy({size, size});
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(-1);
    if (u.edit_title && !u.go) {
        ImGui::SetKeyboardFocusHere();
        u.edit_title = false;
    }
    if (text_field("##title", row.title, wiki::kMaxTitle, &text)) {
        change = ",\"title\":" + jstr(text);
    }
    if (row.data) {
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(wiki_look(Status::InGame).fill), "%s",
                           tr("In the game"));
        ImGui::TextDisabled("%s:%u", row.data->file.c_str(), row.data->line);
    } else {
        for (usize i = 0; i < wiki::kStatusCount; ++i) {
            const bool on = static_cast<usize>(row.status) == i;
            const f32 w =
                ImGui::CalcTextSize(tr(kWikiLooks[i].label)).x + ImGui::GetStyle().FramePadding.x * 2;
            if (i != 0) {
                ImGui::SameLine(0, 4);
                if (ImGui::GetContentRegionAvail().x < w) {
                    ImGui::NewLine();
                }
            }
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  on ? kWikiLooks[i].fill : faded(kWikiLooks[i].fill, 0.35f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, faded(kWikiLooks[i].fill, 0.8f));
            if (ImGui::Button(tr(kWikiLooks[i].label)) && !on) {
                change = std::format(",\"status\":\"{}\"", wiki::status_name(static_cast<Status>(i)));
            }
            ImGui::PopStyleColor(2);
        }
    }
    ImGui::EndGroup();

    ImGui::SeparatorText(tr("Description"));
    if (text_field("##text", std::string(row.text()), wiki::kMaxText, &text, 6)) {
        change = ",\"text\":" + jstr(text);
    }

    if (!row.section->fields.empty()) {
        ImGui::SeparatorText(tr("Fields"));
    }
    const f32 label = std::min(ImGui::GetFontSize() * 9, ImGui::GetContentRegionAvail().x * 0.4f);
    for (const wiki::Field& f : row.section->fields) {
        bool data = false;
        const std::vector<std::string> now = row.values(f, &data);
        // The content has this field for others: a value written here would not change the game.
        if (row.data && now.empty() &&
            std::any_of(r.index.rows.begin(), r.index.rows.end(), [&](const Row& o) {
                return o.section == row.section && o.data && !o.data->get_all(f.data_key()).empty();
            })) {
            continue;
        }
        ImGui::PushID(f.id.c_str());
        const f32 x = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", f.title.c_str());
        ImGui::SameLine(x + label);
        ImGui::BeginGroup();
        const auto set = [&](const std::vector<std::string>& list) {
            change = std::format(",\"fields\":{{{}:{}}}", jstr(f.id), json_list(list));
        };
        if (f.kind == wiki::Kind::Link) {
            std::string last;
            for (const std::string& one : now) {
                const std::string goes = wiki::link_key(r.wiki, f.to, one);
                if (goes == last) {
                    continue;
                }
                last = goes;
                const Row* to = r.index.follow(r.wiki, f, one);
                ImGui::PushID(one.c_str());
                if (!data) {
                    if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
                        set(without(now, one));
                    }
                    ImGui::SameLine(0, gap / 2);
                }
                ImGui::BeginDisabled(!to);
                if (ImGui::Button(to ? std::format("{}##to", to->title).c_str()
                                     : std::format("{} (?)##to", wiki::value_id(one)).c_str())) {
                    go = to->key();
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            std::string chosen;
            if (!data && wiki_pick(e, "##pickto", f.to, &chosen)) {
                std::vector<std::string> list = now;
                const std::string id = chosen.substr(f.to.size() + 1);
                if (std::find(list.begin(), list.end(), id) == list.end()) {
                    list.push_back(id);
                    set(list);
                }
            }
        } else if (data) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextWrapped("%s", joined(now).c_str());
        } else {
            ImGui::SetNextItemWidth(-1);
            const std::string value = joined(now);
            if (text_field("##value", value, wiki::kMaxValue, &text)) {
                set(text.empty() ? std::vector<std::string>() : std::vector<std::string>{text});
            }
        }
        ImGui::EndGroup();
        ImGui::PopID();
    }

    ImGui::SeparatorText(tr("Links"));
    const std::vector<std::string> links = row.entry ? row.entry->links : std::vector<std::string>();
    for (const std::string& l : links) {
        const Row* to = r.index.find(l);
        ImGui::PushID(l.c_str());
        if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
            change = ",\"remove_links\":[" + jstr(l) + "]";
        }
        ImGui::SameLine();
        if (ImGui::Selectable(to ? std::format("{}: {}", to->section->title, to->title).c_str()
                                 : l.c_str()) &&
            to) {
            go = l;
        }
        ImGui::PopID();
    }
    std::string chosen;
    if (wiki_pick(e, "##link", {}, &chosen) && chosen != key) {
        change = ",\"add_links\":[" + jstr(chosen) + "]";
    }
    const u32 self = static_cast<u32>(&row - r.index.rows.data());
    bool told = false;
    for (const wiki::Link& l : r.index.links) {
        if (l.to != self || l.from == self) {
            continue;
        }
        if (!told) {
            ImGui::SeparatorText(tr("Mentioned in"));
            told = true;
        }
        const Row& from = r.index.rows[l.from];
        ImGui::PushID(&l);
        if (ImGui::Selectable(std::format("{}: {}{}{}", from.section->title, from.title, l.field ? " · " : "",
                                          l.field ? l.field->title : std::string())
                                  .c_str())) {
            go = from.key();
        }
        ImGui::PopID();
    }

    if (!r.plan.cards.empty() || (row.entry && !row.entry->cards.empty())) {
        ImGui::SeparatorText(tr("In the plan"));
        const std::vector<std::string> cards = row.entry ? row.entry->cards : std::vector<std::string>();
        for (const std::string& id : cards) {
            const plan::Card* c = r.plan.find(id);
            ImGui::PushID(id.c_str());
            if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
                change = ",\"remove_cards\":[" + jstr(id) + "]";
            }
            ImGui::SameLine();
            const std::string name =
                c ? c->title +
                        (c->status == plan::Status::Done ? std::string(" · ") + tr("Done") : std::string())
                  : id + " (?)";
            if (ImGui::Selectable(name.c_str()) && c) {
                command = "plan.show";
                params = std::format("{{\"card\":{}}}", jstr(id));
            }
            ImGui::PopID();
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##card", tr("Add..."))) {
            if (ImGui::IsWindowAppearing()) {
                u.pick[0] = '\0';
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##pick", tr("Search"), u.pick, sizeof(u.pick));
            const std::string wanted = wiki::lower(u.pick);
            for (const plan::Card& c : r.plan.cards) {
                if ((wanted.empty() || wiki::lower(c.title).find(wanted) != std::string::npos) &&
                    ImGui::Selectable(std::format("{}##{}", c.title, c.id).c_str())) {
                    change = ",\"add_cards\":[" + jstr(c.id) + "]";
                }
            }
            ImGui::EndCombo();
        }
    }

    ImGui::SeparatorText(tr("More"));
    if (!row.section->groups.empty() && row.whole < 0) {
        const std::vector<wiki::Group>& groups = row.section->groups;
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 6);
        if (ImGui::BeginCombo(tr("Group"), row.group < 0
                                               ? tr("Other")
                                               : groups[static_cast<usize>(row.group)].title.c_str())) {
            for (const wiki::Group& g : groups) {
                if (ImGui::Selectable(std::format("{}##{}", g.title, g.id).c_str(),
                                      row.group >= 0 && groups[static_cast<usize>(row.group)].id == g.id)) {
                    change = ",\"group\":" + jstr(g.id);
                }
            }
            ImGui::EndCombo();
        }
    }
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 6);
    if (text_field(tr("Consists of"), row.entry ? joined(row.entry->parts) : std::string(), wiki::kMaxValue,
                   &text)) {
        change = ",\"parts\":" + json_list(split(text));
    }
    tip(tr("Entries shown inside this one, their ids with commas between them: oak_*, acorn"));
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 6);
    if (text_field(tr("Picture"), row.entry ? row.entry->picture : std::string(), 500, &text)) {
        change = ",\"picture\":" + jstr(text);
    }
    tip(tr("A .png or .vfmodel.toml, relative to the file of the encyclopedia"));
    if (row.data) {
        ImGui::TextDisabled("id: %s", key.c_str());
    } else {
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 6);
        if (text_field("id", std::string(row.id), 64, &text) && !text.empty()) {
            change = ",\"rename\":" + jstr(text);
        }
        tip(tr("The name in files and for agents: a-z, 0-9, - and _. The same as in the content, and the "
               "entry becomes \"in the game\" by itself"));
        ImGui::Spacing();
        if (ImGui::Button(tr("Delete Entry"))) {
            command = "wiki.remove";
            params = std::format("{{\"entries\":[{}]}}", jstr(key));
        }
        tip(tr("With the links to it. Ctrl+Z brings it back"), Action::WikiDelete, "wiki.remove");
    }
    ImGui::PopID();

    // `row` is gone after a command.
    const std::string section = row.section->id;
    if (!go.empty()) {
        wiki_go({go.substr(0, go.find('/')), {}, go});
    }
    if (!change.empty()) {
        const bool renamed = change.starts_with(",\"rename\"");
        if (run(e, "wiki.set", std::format("{{\"entries\":[{{\"entry\":{}{}}}]}}", jstr(key), change)) &&
            renamed) {
            u.at.entry = section + "/" + text;
        }
    } else if (command == "plan.show") {
        if (e.plan.path == r.plan_path ||
            run(e, "plan.open", std::format("{{\"path\":{}}}", jstr(r.plan_path)))) {
            run(e, command, params);
        }
    } else if (!command.empty()) {
        run(e, command, params);
    }
}

// The section itself: its name, groups and fields.
void Editor::wiki_section(VfEngine& e, const wiki::Section& s) {
    const wiki::Wiki& w = e.wiki.wiki;
    std::string change, text;
    std::vector<wiki::Field> fields = s.fields;
    bool edited = false, remove = false;
    ImGui::PushID(s.id.c_str());
    if (ImGui::Button(tr("Done"))) {
        m_wiki.setup = false;
    }
    ImGui::SeparatorText(tr("Section"));
    ImGui::SetNextItemWidth(-1);
    if (text_field("##title", s.title, wiki::kMaxTitle, &text) && !text.empty()) {
        change = ",\"title\":" + jstr(text);
    }
    if (!s.source.empty()) {
        ImGui::TextDisabled("%s", tr("Entries come from the content of the game:"));
        for (const std::string& f : s.source) {
            ImGui::BulletText("%s", f.c_str());
        }
    }
    ImGui::SeparatorText(tr("Groups"));
    ImGui::TextWrapped("%s", tr("Headings of the entries. On the right: ids that are in it by themselves, "
                                "with commas between them: *_ore, coal"));
    std::vector<wiki::Group> groups = s.groups;
    bool regrouped = false;
    for (usize i = 0; i < groups.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        if (text_field("##group", groups[i].title, wiki::kMaxTitle, &text) && !text.empty()) {
            groups[i].title = text;
            regrouped = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() * 2 - ImGui::GetStyle().ItemSpacing.x * 2);
        if (text_field("##match", joined(groups[i].match), wiki::kMaxValue, &text)) {
            groups[i].match = split(text);
            regrouped = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
            std::swap(groups[i], groups[i - 1]);
            regrouped = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
            groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
            regrouped = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    if (ImGui::Button(tr("Add Group"))) {
        wiki::Group g;
        for (u32 n = 1; g.id.empty() || std::any_of(groups.begin(), groups.end(),
                                                    [&](const wiki::Group& o) { return o.id == g.id; });
             ++n) {
            g.id = std::format("group-{}", n);
        }
        g.title = tr("New group");
        groups.push_back(std::move(g));
        regrouped = true;
    }
    ImGui::SeparatorText(tr("Fields"));
    ImGui::TextWrapped("%s",
                       tr("What is worth knowing about every entry here: health, damage, what it drops."));
    const f32 em = ImGui::GetFontSize();
    for (usize i = 0; i < fields.size(); ++i) {
        wiki::Field& f = fields[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(em * 9);
        if (text_field("##name", f.title, wiki::kMaxTitle, &text) && !text.empty()) {
            f.title = text;
            edited = true;
        }
        ImGui::SameLine();
        const wiki::Section* to = w.find_section(f.to);
        ImGui::SetNextItemWidth(em * 10);
        if (ImGui::BeginCombo("##kind", f.kind == wiki::Kind::Link && to
                                            ? std::format("-> {}", to->title).c_str()
                                            : tr(kKinds[static_cast<usize>(f.kind)]))) {
            for (const wiki::Kind k : {wiki::Kind::Text, wiki::Kind::Number, wiki::Kind::Grid}) {
                if (ImGui::Selectable(tr(kKinds[static_cast<usize>(k)]), f.kind == k) && f.kind != k) {
                    f.kind = k;
                    f.to.clear();
                    edited = true;
                }
            }
            ImGui::SeparatorText(tr("Link"));
            for (const wiki::Section& o : w.sections) {
                if (ImGui::Selectable(std::format("-> {}##{}", o.title, o.id).c_str(), f.to == o.id) &&
                    f.to != o.id) {
                    f.kind = wiki::Kind::Link;
                    f.to = o.id;
                    edited = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
            fields.erase(fields.begin() + static_cast<std::ptrdiff_t>(i));
            edited = true;
            ImGui::PopID();
            break;
        }
        tip(tr("With its values in all entries. Ctrl+Z brings them back"));
        ImGui::SameLine();
        bool needed = !f.optional;
        if (ImGui::Checkbox("##needed", &needed)) {
            f.optional = !needed;
            edited = true;
        }
        tip(tr("Has to be written: an entry in the plans without it is unfinished"));
        ImGui::PopID();
    }
    if (ImGui::Button(tr("Add Field"))) {
        std::string id;
        for (u32 n = 1; id.empty() || s.find(id); ++n) {
            id = std::format("field-{}", n);
        }
        wiki::Field fresh;
        fresh.id = id;
        fresh.title = tr("New field");
        fields.push_back(std::move(fresh));
        edited = true;
    }
    tip(nullptr, Action::None, "wiki.set");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("id: %s", s.id.c_str());
    if (ImGui::Button(tr("Delete Section"))) {
        remove = true;
    }
    tip(tr("With its entries. Ctrl+Z brings it back"), Action::None, "wiki.remove");
    ImGui::PopID();
    if (edited) {
        change = ",\"fields\":" + section_fields(fields);
    }
    if (regrouped) {
        change = ",\"groups\":" + section_groups(groups);
    }
    if (remove) {
        run(e, "wiki.remove", std::format("{{\"sections\":[{}]}}", jstr(s.id)));
    } else if (!change.empty()) {
        run(e, "wiki.set", std::format("{{\"sections\":[{{\"id\":{}{}}}]}}", jstr(s.id), change));
    }
}

} // namespace vf::editor
