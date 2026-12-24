// The Encyclopedia page (ADR-090): sections with their groups on the left, the main page or entries as tiles
// in the middle, the open entry on the right (wiki_entry.cpp). Every change is a wiki.* command, so an agent
// can do all of it too.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "editor/wiki_ui.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

using wiki::Row;

constexpr u64 kLookNs = 1'000'000'000ull; // how often the files are looked at
constexpr usize kMaxBack = 100, kHomeLines = 8;
constexpr platform::FileFilter kWikiFilters[] = {{"VoxForge encyclopedia (*.vfwiki.toml)", "toml"}};

// A title in at most two lines of a tile, in the middle.
void tile_title(const std::string& title, ImVec2 at, f32 width) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    const f32 size = ImGui::GetFontSize();
    const char *s = title.c_str(), *end = s + title.size();
    for (i32 line = 0; line < 2 && s < end; ++line) {
        const char* stop = font->CalcWordWrapPosition(size, s, end, width);
        stop = stop == s ? end : stop;
        std::string text(s, stop);
        if (line == 1 && stop < end) {
            text += "...";
        }
        const f32 w = std::min(width, ImGui::CalcTextSize(text.c_str()).x);
        const ImVec4 clip(at.x, at.y, at.x + width, at.y + size * 4);
        dl->AddText(font, size, {at.x + (width - w) / 2, at.y + static_cast<f32>(line) * size * 1.1f},
                    ImGui::GetColorU32(ImGuiCol_Text), text.c_str(), nullptr, 0, &clip);
        for (s = stop; s < end && *s == ' ';) {
            ++s;
        }
    }
}

// Tiles of a section without pictures would be nothing but letters.
bool has_pictures(const wiki::Index& x, const wiki::Section& s) {
    return !s.pictures.empty() || !s.picture_from.empty() ||
           std::any_of(x.rows.begin(), x.rows.end(),
                       [&](const Row& r) { return r.section == &s && r.entry && !r.entry->picture.empty(); });
}

bool contains(const std::vector<u32>& list, u32 v) { // sorted
    return std::binary_search(list.begin(), list.end(), v);
}

} // namespace

void Editor::toggle_wiki(VfEngine& e) {
    if (e.wiki.shown) {
        run(e, "wiki.show", R"({"show":false})");
        return;
    }
    if (!e.wiki.open && !m_wiki.last_path.empty() && platform::file_exists(m_wiki.last_path)) {
        run(e, "wiki.open", std::format("{{\"path\":{}}}", jstr(m_wiki.last_path)));
    }
    run(e, "wiki.show", "{}");
}

void Editor::wiki_file(VfEngine& e, std::string path, bool create) {
    if (create && !path.ends_with(wiki::kWikiExt)) {
        for (const std::string_view ext : {".toml", ".vfwiki"}) {
            path.resize(path.ends_with(ext) ? path.size() - ext.size() : path.size());
        }
        path += wiki::kWikiExt;
    }
    if (run(e, create ? "wiki.new" : "wiki.open",
            create ? std::format("{{\"path\":{},\"title\":{}}}", jstr(path), jstr(tr("Encyclopedia")))
                   : std::format("{{\"path\":{}}}", jstr(path)))) {
        run(e, "wiki.show", "{}");
    }
}

// ---- where the page is ----

void Editor::wiki_go(WikiUi::Place to) {
    m_wiki.next = std::move(to);
    m_wiki.go = true;
}

void Editor::wiki_step(bool forward) {
    WikiUi& u = m_wiki;
    std::vector<WikiUi::Place>&from = forward ? u.forward : u.back, &to = forward ? u.back : u.forward;
    if (from.empty()) {
        return;
    }
    to.push_back(u.at);
    u.at = from.back();
    from.pop_back();
    u.scroll = 3;
    u.edit = u.setup = u.problems = false;
    u.filter.clear();
    u.status = -1;
}

void Editor::wiki_add(VfEngine& e) {
    WikiUi& u = m_wiki;
    const std::vector<wiki::Section>& all = e.wiki.wiki.sections;
    if (!e.wiki.open || all.empty()) {
        return;
    }
    const std::string section = e.wiki.wiki.find_section(u.at.section) ? u.at.section : all.front().id;
    const std::string group =
        section == u.at.section && !u.at.group.empty() ? ",\"group\":" + jstr(u.at.group) : "";
    std::string result;
    if (!run(e, "wiki.set",
             std::format("{{\"entries\":[{{\"entry\":{},\"title\":{}{}}}]}}", jstr(section),
                         jstr(tr("New entry")), group),
             &result)) {
        return;
    }
    yyjson_doc* doc = yyjson_read(result.data(), result.size(), 0);
    if (const char* id =
            yyjson_get_str(yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(doc), "created"), 0))) {
        wiki_go({section, group.empty() ? std::string() : u.at.group, id});
        u.edit = u.edit_title = true;
        u.setup = u.problems = false;
        u.filter.clear();
        u.status = -1;
    }
    yyjson_doc_free(doc);
}

void Editor::wiki_action(VfEngine& e, Action a) {
    if (a == Action::WikiAdd) {
        wiki_add(e);
    } else if (a == Action::WikiDelete) {
        const Row* row = e.wiki.index.find(m_wiki.at.entry);
        if (row && row->entry && !row->data) {
            run(e, "wiki.remove", std::format("{{\"entries\":[{}]}}", jstr(m_wiki.at.entry)));
        }
    } else if (a == Action::WikiFind) {
        m_wiki.focus_filter = true;
    } else if (a == Action::WikiBack || a == Action::WikiForward) {
        wiki_step(a == Action::WikiForward);
    }
}

// ---- the page ----

void Editor::wiki_page(VfEngine& e) {
    WikiUi& u = m_wiki;
    WikiRuntime& r = e.wiki;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("###wiki", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (r.open && platform::now_ns() >= r.next_look_ns) { // somebody may have written the files
        r.next_look_ns = platform::now_ns() + kLookNs;
        std::string ignored;
        (void)refresh_wiki(r, &ignored); // r.broken tells
    }
    if (r.open && u.path != r.path) {
        u.path = u.last_path = r.path;
        u.at = {};
        u.back.clear();
        u.forward.clear();
        ImGui::MarkIniSettingsDirty();
    }
    if (r.open && u.revision != r.revision) {
        u.revision = r.revision;
        u.found = wiki_problems(r);
        wiki_forget_pictures();
        u.shown_for.clear();
        u.choices_for += "?"; // the same section: what is chosen stays
    }
    if (!r.focus.empty()) { // wiki.show {entry}
        const Row* row = r.index.find(r.focus);
        wiki_go(row ? WikiUi::Place{row->section->id, {}, r.focus} : WikiUi::Place{r.focus, {}, {}});
        u.filter.clear();
        u.status = -1;
        u.problems = false;
        u.open_setup = r.focus_edit && !row;
        u.setup = false;
        u.edit = u.edit_title = r.focus_edit && row;
        r.focus.clear();
    }
    if (!r.focus_text.empty()) { // wiki.show {text}
        u.filter = r.focus_text;
        u.problems = false;
        r.focus_text.clear();
    }
    wiki_pictures_begin();
    wiki_bar(e);
    if (!r.open) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", tr("An encyclopedia holds everything there is in the game or will be: "
                                    "monsters, items, mechanics. Open or start one."));
        ImGui::End();
        return;
    }
    const f32 em = ImGui::GetFontSize(), wide = ImGui::GetContentRegionAvail().x,
              gap = ImGui::GetStyle().ItemSpacing.x;
    const Row* open = r.index.find(u.at.entry);
    const wiki::Section* section = r.wiki.find_section(u.at.section);
    const bool side = open || (u.setup && section);
    const f32 left = std::min(em * 14, wide * 0.22f), right = side ? std::min(em * 30, wide * 0.4f) : 0;
    wiki_sections(e, left);
    ImGui::SameLine();
    ImGui::BeginChild("##middle", ImVec2(side ? wide - left - right - gap * 2 : 0, 0),
                      ImGuiChildFlags_AlwaysUseWindowPadding);
    if (u.problems) {
        heading(tr("Unfinished"), 1.4f);
        wiki_problems_list(e, u.found.size());
    } else if (!section && u.filter.empty() && u.status < 0) {
        wiki_home(e);
    } else {
        wiki_list(e);
    }
    ImGui::EndChild();
    if (side) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, faded(ImGui::GetColorU32(ImGuiCol_FrameBg), 0.45f));
        ImGui::BeginChild("##entry", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
        // At most one command per frame changes the rows, and it comes last in each of these.
        open = r.index.find(u.at.entry); // the list before may have changed them
        section = r.wiki.find_section(u.at.section);
        if (open && u.edit) {
            wiki_edit(e, *open);
        } else if (open) {
            wiki_read(e, *open);
        } else if (section) {
            wiki_section(e, *section);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    if (u.go) {
        if (!(u.at == u.next)) {
            u.back.push_back(u.at);
            if (u.back.size() > kMaxBack) {
                u.back.erase(u.back.begin());
            }
            u.forward.clear();
            u.edit = u.edit && u.edit_title; // a new entry begins as a form
            u.setup = u.setup && u.next.entry.empty() && u.next.section == u.at.section;
            u.at = u.next;
        }
        u.setup = u.setup || u.open_setup;
        u.open_setup = u.go = false;
        u.scroll = 3;
    }
    wiki_pictures_end();
    ImGui::End();
}

void Editor::wiki_bar(VfEngine& e) {
    WikiUi& u = m_wiki;
    WikiRuntime& r = e.wiki;
    const f32 em = ImGui::GetFontSize();
    if (r.open) {
        ImGui::BeginDisabled(u.back.empty());
        if (ImGui::ArrowButton("##back", ImGuiDir_Left)) {
            wiki_step(false);
        }
        ImGui::EndDisabled();
        tip(tr("Back to what was open"), Action::WikiBack);
        ImGui::SameLine(0, 2);
        ImGui::BeginDisabled(u.forward.empty());
        if (ImGui::ArrowButton("##forward", ImGuiDir_Right)) {
            wiki_step(true);
        }
        ImGui::EndDisabled();
        tip(nullptr, Action::WikiForward);
        ImGui::SameLine();
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s", u.filter.c_str());
        ImGui::SetNextItemWidth(em * 16);
        if (u.focus_filter) {
            ImGui::SetKeyboardFocusHere();
            u.focus_filter = false;
        }
        if (ImGui::InputTextWithHint("##find", tr("Search in everything"), buf, sizeof(buf))) {
            u.filter = buf;
            u.problems = false;
        }
        tip(tr("In all sections: title, id and text"), Action::WikiFind, "wiki.find");
        usize count[wiki::kStatusCount] = {};
        for (const Row& row : r.index.rows) {
            count[static_cast<usize>(row.status)] += !wiki_hidden(row) && row.whole < 0 ? 1 : 0;
        }
        for (usize i = 0; i < wiki::kStatusCount; ++i) { // the legend is a filter too
            ImGui::SameLine();
            const bool on = u.status == static_cast<i32>(i);
            const ImU32 fill = kWikiLooks[i].fill;
            ImGui::PushStyleColor(ImGuiCol_Button, on ? fill : faded(fill, 0.3f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, faded(fill, 0.8f));
            if (ImGui::Button(
                    std::format("{} {}###status{}", tr(kWikiLooks[i].label), count[i], i).c_str())) {
                u.status = on ? -1 : static_cast<i32>(i);
                u.problems = false;
            }
            ImGui::PopStyleColor(2);
            tip(tr("Show only these"));
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(r.wiki.sections.empty());
        if (ImGui::Button(tr("Add Entry"))) {
            wiki_add(e);
        }
        ImGui::EndDisabled();
        tip(nullptr, Action::WikiAdd, "wiki.set");
        ImGui::SameLine();
    }
    if (ImGui::Button(tr("Project Plan"))) {
        if (!e.plan.open && !r.plan_path.empty() && platform::file_exists(r.plan_path)) {
            run(e, "plan.open", std::format("{{\"path\":{}}}", jstr(r.plan_path)));
        }
        toggle_plan(e);
    }
    tip(nullptr, Action::TogglePlan, "plan.show");
    ImGui::SameLine();
    if (ImGui::Button(tr("Back to the Editor"))) {
        toggle_wiki(e);
    }
    tip(nullptr, Action::ToggleWiki);
    ImGui::SameLine();
    if (ImGui::Button(std::format("{}###file", tr("File")).c_str())) {
        ImGui::OpenPopup("##file");
    }
    if (ImGui::BeginPopup("##file")) {
        if (ImGui::MenuItem(tr("Open..."))) {
            platform::window_file_dialog(m_window, kDialogOpenWiki, false, kWikiFilters, 1, nullptr);
        }
        if (ImGui::MenuItem(tr("New..."))) {
            platform::window_file_dialog(m_window, kDialogNewWiki, true, kWikiFilters, 1, "game.vfwiki.toml");
        }
        ImGui::EndPopup();
    }
    if (!r.broken.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 90, 80, 255));
        ImGui::TextWrapped("%s: %s", tr("The file has a mistake, the last good one is shown"),
                           r.broken.c_str());
        ImGui::PopStyleColor();
    }
}

void Editor::wiki_sections(VfEngine& e, f32 width) {
    WikiUi& u = m_wiki;
    const WikiRuntime& r = e.wiki;
    ImGui::BeginChild("##sections", ImVec2(width, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    std::map<const wiki::Section*, usize> count;
    std::map<i32, usize> grouped; // of the chosen section
    for (const Row& row : r.index.rows) {
        if (row.whole < 0) {
            ++count[row.section];
            grouped[row.group] += row.section->id == u.at.section ? 1 : 0;
        }
    }
    const bool plain = u.filter.empty() && !u.problems;
    const auto choose = [&](const std::string& id, const std::string& group, const std::string& title,
                            usize n) {
        ImGui::PushID(id.c_str());
        ImGui::PushID(group.c_str());
        const std::string number = n == 0 ? std::string() : std::format("{}", n);
        const f32 end = ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX();
        if (ImGui::Selectable(title.c_str(), plain && u.at.section == id && u.at.group == group)) {
            wiki_go({id, group, {}});
            u.filter.clear();
            u.problems = false;
            u.status = -1;
        }
        ImGui::SameLine(end - ImGui::CalcTextSize(number.c_str()).x);
        ImGui::TextDisabled("%s", number.c_str());
        ImGui::PopID();
        ImGui::PopID();
    };
    choose({}, {}, tr("Main page"), 0);
    ImGui::Separator();
    for (const wiki::Section& s : r.wiki.sections) {
        if (!s.inside.empty() && u.at.section != s.id) {
            continue; // seen inside other entries
        }
        choose(s.id, {}, s.title, count[&s]);
        if (s.id == u.at.section && !s.groups.empty()) {
            ImGui::Indent();
            for (usize g = 0; g < s.groups.size(); ++g) {
                choose(s.id, s.groups[g].id, s.groups[g].title, grouped[static_cast<i32>(g)]);
            }
            ImGui::Unindent();
        }
    }
    ImGui::Spacing();
    if (ImGui::Button(tr("Add Section"))) {
        std::string id;
        for (u32 n = 1; id.empty() || r.wiki.find_section(id); ++n) {
            id = std::format("section-{}", n);
        }
        if (run(e, "wiki.set",
                std::format("{{\"sections\":[{{\"id\":{},\"title\":{}}}]}}", jstr(id),
                            jstr(tr("New section"))))) {
            u.back.push_back(u.at);
            u.at = {id, {}, {}};
            u.setup = true;
            u.filter.clear();
            u.problems = false;
            u.status = -1;
        }
    }
    tip(tr("Its name and fields: the button Section above its entries"), Action::None, "wiki.set");
    ImGui::EndChild();
}

// ---- the main page ----

void Editor::wiki_home(VfEngine& e) {
    WikiUi& u = m_wiki;
    const WikiRuntime& r = e.wiki;
    const f32 em = ImGui::GetFontSize();
    heading(r.wiki.title.empty() ? tr("Encyclopedia") : r.wiki.title.c_str(), 1.7f);
    ImGui::Spacing();
    const f32 pic = em * 3.4f, pad = em * 0.6f, width = pic * 4 + pad * 5, height = pic + em * 4.2f;
    const f32 end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for (const wiki::Section& s : r.wiki.sections) {
        if (!s.inside.empty()) {
            continue;
        }
        usize count = 0, planned = 0;
        std::map<i32, std::vector<const Row*>> by_group;
        for (const Row& row : r.index.rows) {
            if (row.section == &s && row.whole < 0) {
                ++count;
                planned += row.status == wiki::Status::InGame ? 0 : 1;
                by_group[row.group].push_back(&row);
            }
        }
        std::vector<const Row*> look; // one of every group, then the second ones
        for (usize k = 0; look.size() < 4 && k < count; ++k) {
            for (const auto& [group, rows] : by_group) {
                if (k < rows.size() && look.size() < 4) {
                    look.push_back(rows[k]);
                }
            }
        }
        if (!first) {
            ImGui::SameLine(0, pad);
            if (ImGui::GetCursorScreenPos().x + width > end) {
                ImGui::NewLine();
            }
        }
        first = false;
        ImGui::PushID(s.id.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##section", {width, height})) {
            wiki_go({s.id, {}, {}});
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(at, {at.x + width, at.y + height},
                          ImGui::IsItemHovered() ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
                                                 : faded(ImGui::GetColorU32(ImGuiCol_FrameBg), 0.6f),
                          em * 0.4f);
        const bool drawn = has_pictures(r.index, s);
        for (usize i = 0; i < look.size(); ++i) {
            if (drawn) {
                wiki_picture(e, *look[i], at.x + pad + static_cast<f32>(i) * (pic + pad), at.y + pad, pic);
            } else if (i < 3) {
                const ImVec4 clip(at.x, at.y, at.x + width - pad, at.y + height);
                dl->AddText(ImGui::GetFont(), em, {at.x + pad, at.y + pad + static_cast<f32>(i) * em * 1.15f},
                            ImGui::GetColorU32(ImGuiCol_TextDisabled), look[i]->title.c_str(), nullptr, 0,
                            &clip);
            }
        }
        const f32 y = at.y + pic + pad * 2;
        dl->AddText(ImGui::GetFont(), em * 1.2f, {at.x + pad, y}, ImGui::GetColorU32(ImGuiCol_Text),
                    s.title.c_str());
        std::string line = std::format("{}: {}", tr("Entries"), count);
        line += planned != 0 ? std::format(" · {}: {}", tr("not in the game yet"), planned) : std::string();
        dl->AddText({at.x + pad, y + em * 1.5f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), line.c_str());
        ImGui::PopID();
    }

    ImGui::Spacing();
    std::vector<const Row*> latest;
    for (const Row& row : r.index.rows) {
        if (row.entry && !row.entry->changed.empty()) {
            latest.push_back(&row);
        }
    }
    std::stable_sort(latest.begin(), latest.end(),
                     [](const Row* a, const Row* b) { return a->entry->changed > b->entry->changed; });
    if (ImGui::BeginTable("##news", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::SeparatorText(std::format("{}: {}###unfinished", tr("Unfinished"), u.found.size()).c_str());
        wiki_problems_list(e, kHomeLines);
        if (u.found.size() > kHomeLines && ImGui::Button(tr("Show All"))) {
            u.problems = true;
        }
        ImGui::TableNextColumn();
        ImGui::SeparatorText(tr("Changed lately"));
        for (usize i = 0; i < latest.size() && i < kHomeLines; ++i) {
            const Row& row = *latest[i];
            const f32 stop = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable(std::format("{}##{}", row.title, row.key()).c_str())) {
                wiki_go({row.section->id, {}, row.key()});
            }
            const std::string note = row.section->title + " · " + row.entry->changed;
            ImGui::SameLine();
            ImGui::SetCursorPosX(stop - ImGui::CalcTextSize(note.c_str()).x);
            ImGui::TextDisabled("%s", note.c_str());
        }
        ImGui::EndTable();
    }
}

void Editor::wiki_problems_list(VfEngine& e, usize limit) {
    WikiUi& u = m_wiki;
    if (u.found.empty()) {
        ImGui::TextDisabled("%s", tr("Nothing: everything is written"));
    }
    for (usize i = 0; i < u.found.size() && i < limit; ++i) {
        const wiki::Problem& p = u.found[i];
        const Row* row = e.wiki.index.find(p.entry);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(row ? row->title.c_str() : tr("Content"), row && p.entry == u.at.entry) &&
            row) {
            wiki_go({u.problems ? u.at.section : row->section->id, {}, p.entry});
        }
        ImGui::Indent();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", p.fields.empty()
                                     ? p.text.c_str()
                                     : std::format("{}: {}", tr("Not filled in"), p.fields).c_str());
        ImGui::PopStyleColor();
        ImGui::Unindent();
        ImGui::PopID();
    }
}

// ---- the entries ----

void Editor::wiki_collect(VfEngine& e) {
    WikiUi& u = m_wiki;
    const wiki::Index& x = e.wiki.index;
    const auto index_of = [&](const Row& r) { return static_cast<u32>(&r - x.rows.data()); };
    if (u.choices_for != u.at.section + "\n") {
        std::map<std::string, std::string> chosen;
        for (const WikiUi::Choice& c : u.choices) {
            chosen[c.id] = u.choices_for.starts_with(u.at.section + "\n") ? c.value : std::string();
        }
        u.choices_for = u.at.section + "\n";
        u.choices.clear();
        const auto add = [&](WikiUi::Choice& c, const std::string& value, const std::string& title, u32 row) {
            auto it = std::find_if(c.options.begin(), c.options.end(),
                                   [&](const WikiUi::Option& o) { return o.value == value; });
            if (it == c.options.end()) {
                it = c.options.insert(it, {value, title, {}});
            }
            it->rows.push_back(row);
        };
        for (const wiki::Section& s : e.wiki.wiki.sections) {
            for (const wiki::Field& f : s.fields) {
                const bool own = s.id == u.at.section, back = !own && f.to == u.at.section;
                if (!f.filter || (!own && !back)) {
                    continue;
                }
                WikiUi::Choice c;
                c.id = s.id + "." + f.id;
                c.title = back && !f.back.empty() ? f.back : f.title;
                for (const Row& row : x.rows) {
                    if (own && f.kind != wiki::Kind::Link && row.section == &s) {
                        for (const std::string& v : row.values(f)) {
                            const auto name = f.names.find(v);
                            add(c, v, name == f.names.end() ? v : name->second, index_of(x.whole(row)));
                        }
                    }
                }
                for (const wiki::Link& l : x.links) {
                    if (l.field == &f) {
                        const Row &from = x.rows[l.from], &to = x.rows[l.to];
                        const Row &choice = own ? to : from, &has = own ? from : to;
                        add(c, choice.key(), choice.title, index_of(x.whole(has)));
                    }
                }
                for (WikiUi::Option& o : c.options) {
                    std::sort(o.rows.begin(), o.rows.end());
                }
                std::sort(c.options.begin(), c.options.end(),
                          [](const WikiUi::Option& a, const WikiUi::Option& b) { return a.title < b.title; });
                const std::string& before = chosen[c.id];
                if (std::any_of(c.options.begin(), c.options.end(),
                                [&](const WikiUi::Option& o) { return o.value == before; })) {
                    c.value = before;
                }
                if (c.options.size() > 1) {
                    u.choices.push_back(std::move(c));
                }
            }
        }
    }
    std::string choice = std::format("{}\n{}\n{}\n{}\n", u.at.section, u.at.group, u.status, u.filter);
    for (const WikiUi::Choice& c : u.choices) {
        choice += c.value + "\n";
    }
    if (u.shown_for == choice) {
        return;
    }
    u.shown_for = choice;
    u.shown.clear();
    const std::string wanted = wiki::lower(u.filter);
    const bool many = u.at.section.empty() || !wanted.empty();
    std::map<std::pair<usize, usize>, WikiUi::Block> blocks; // by section and group, in their order
    for (u32 i = 0; i < x.rows.size(); ++i) {
        const Row &row = x.rows[i], &whole = x.whole(row);
        const u32 at = index_of(whole);
        if ((wiki_hidden(row) && (many || row.section->id != u.at.section)) ||
            (!many && row.section->id != u.at.section) ||
            (u.status >= 0 && static_cast<i32>(whole.status) != u.status) ||
            (!wanted.empty() && wiki::lower(row.title).find(wanted) == std::string::npos &&
             wiki::lower(row.id).find(wanted) == std::string::npos &&
             wiki::lower(row.text()).find(wanted) == std::string::npos)) {
            continue;
        }
        const std::vector<wiki::Group>& groups = row.section->groups;
        const usize g = many ? 0 : row.group < 0 ? groups.size() : static_cast<usize>(row.group);
        if (!many) {
            bool fits = u.at.group.empty() || (g < groups.size() && groups[g].id == u.at.group);
            for (const WikiUi::Choice& c : u.choices) {
                for (const WikiUi::Option& o : c.options) {
                    fits = fits && (o.value != c.value || contains(o.rows, at));
                }
            }
            if (!fits) {
                continue;
            }
        }
        WikiUi::Block& b = blocks[{static_cast<usize>(row.section - e.wiki.wiki.sections.data()), g}];
        if (b.title.empty()) {
            b.key = std::format("{}/{}", row.section->id, many ? "*" : g < groups.size() ? groups[g].id : "");
            b.title = many ? row.section->title : g < groups.size() ? groups[g].title : tr("Other");
        }
        if (std::find(b.rows.begin(), b.rows.end(), at) == b.rows.end()) {
            b.rows.push_back(at);
        }
    }
    for (auto& [order, b] : blocks) {
        u.shown.push_back(std::move(b));
    }
}

bool Editor::wiki_block_head(const WikiUi::Block& b, bool many) {
    if (!many) {
        return true;
    }
    bool& closed = m_wiki.closed[b.key];
    if (m_wiki.scroll != 0 && closed) { // the open entry has to be seen
        closed = false;
    }
    ImGui::SetNextItemOpen(!closed);
    ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32_BLACK_TRANS);
    const bool open =
        ImGui::CollapsingHeader(std::format("{}   {}###{}", b.title, b.rows.size(), b.key).c_str());
    ImGui::PopStyleColor();
    closed = !open;
    return open;
}

void Editor::wiki_list(VfEngine& e) {
    WikiUi& u = m_wiki;
    wiki_collect(e);
    const wiki::Section* s = u.filter.empty() ? e.wiki.wiki.find_section(u.at.section) : nullptr;
    heading(s                  ? s->title.c_str()
            : u.filter.empty() ? tr("All sections")
                               : std::format("{}: {}", tr("Search"), u.filter).c_str(),
            1.4f);
    if (s) {
        const f32 em = ImGui::GetFontSize();
        const f32 end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (WikiUi::Choice& c : u.choices) {
            const auto now = std::find_if(c.options.begin(), c.options.end(),
                                          [&](const WikiUi::Option& o) { return o.value == c.value; });
            ImGui::PushID(c.id.c_str());
            ImGui::SetNextItemWidth(em * 11);
            if (ImGui::BeginCombo("##choice", now == c.options.end()
                                                  ? c.title.c_str()
                                                  : std::format("{}: {}", c.title, now->title).c_str())) {
                if (ImGui::Selectable(tr("Any"), c.value.empty())) {
                    c.value.clear();
                }
                for (const WikiUi::Option& o : c.options) {
                    if (ImGui::Selectable(std::format("{}##{}", o.title, o.value).c_str(),
                                          o.value == c.value)) {
                        c.value = o.value;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            ImGui::SameLine();
            if (ImGui::GetCursorScreenPos().x + em * 11 > end) {
                ImGui::NewLine();
            }
        }
        if (ImGui::Button(tr("Section"))) {
            wiki_go({u.at.section, u.at.group, {}});
            u.setup = !u.setup || !u.at.entry.empty();
        }
        tip(tr("Its name, groups and fields"));
        ImGui::SameLine();
    }
    const bool drawn = !s || has_pictures(e.wiki.index, *s);
    if (!drawn) {
        ImGui::NewLine();
    } else if (ImGui::Button(u.tiles ? tr("As a list") : tr("As tiles"))) {
        u.tiles = !u.tiles;
        u.scroll = 3;
        ImGui::MarkIniSettingsDirty();
    }
    ImGui::Spacing();
    if (u.shown.empty()) {
        ImGui::TextDisabled("%s", tr("No entries here"));
    }
    const bool heads = u.shown.size() > 1 || !s || !u.at.group.empty();
    for (const WikiUi::Block& b : u.shown) {
        ImGui::PushID(b.key.c_str());
        if (wiki_block_head(b, heads)) {
            if (u.tiles && drawn) {
                wiki_tiles(e, b.rows);
            } else {
                wiki_rows(e, b.rows, !s);
            }
        }
        ImGui::PopID();
    }
    u.scroll -= u.scroll != 0 ? 1 : 0;
}

void Editor::wiki_tiles(VfEngine& e, const std::vector<u32>& rows) {
    WikiUi& u = m_wiki;
    const wiki::Index& x = e.wiki.index;
    const Row* open = x.find(u.at.entry);
    const f32 em = ImGui::GetFontSize(), pic = em * 5.4f, pad = em * 0.7f, gap = em * 0.25f;
    const f32 width = pic + pad * 2, height = pic + pad * 2 + em * 2.5f;
    const usize columns = static_cast<usize>(
        std::max(1.0f, std::floor((ImGui::GetContentRegionAvail().x + gap) / (width + gap))));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    for (usize i = 0; i < rows.size(); ++i) {
        const Row& row = x.rows[rows[i]];
        const std::string key = row.key();
        if (i % columns != 0) {
            ImGui::SameLine();
        }
        ImGui::PushID(key.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##tile", {width, height})) {
            wiki_go({u.at.section, u.at.group, key});
        }
        const bool on = open && &x.whole(*open) == &row;
        if (on && u.scroll != 0 && !ImGui::IsItemVisible()) {
            ImGui::SetScrollHereY(0.3f);
        }
        if (ImGui::IsItemVisible()) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 end(at.x + width, at.y + height);
            if (on || ImGui::IsItemHovered()) {
                dl->AddRectFilled(at, end,
                                  ImGui::GetColorU32(on ? ImGuiCol_HeaderActive : ImGuiCol_HeaderHovered),
                                  em * 0.4f);
            }
            wiki_picture(e, row, at.x + pad, at.y + pad, pic);
            if (row.status != wiki::Status::InGame) { // most are in the game: only the others are marked
                dl->AddCircleFilled({at.x + pad + pic - em * 0.5f, at.y + pad + em * 0.5f}, em * 0.3f,
                                    wiki_look(row.status).fill);
            }
            tile_title(row.title, {at.x + em * 0.1f, at.y + pad * 1.4f + pic}, width - em * 0.2f);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && !row.text().empty()) {
            ImGui::SetTooltip("%s", std::string(row.text().substr(0, row.text().find('\n'))).c_str());
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::Spacing();
}

void Editor::wiki_rows(VfEngine& e, const std::vector<u32>& rows, bool many) {
    WikiUi& u = m_wiki;
    const wiki::Index& x = e.wiki.index;
    const Row* open = x.find(u.at.entry);
    const f32 em = ImGui::GetFontSize(), size = std::round(ImGui::GetTextLineHeight() * 2.4f);
    const bool drawn = !rows.empty() && has_pictures(x, *x.rows[rows.front()].section);
    for (const u32 i : rows) {
        const Row& row = x.rows[i];
        const std::string key = row.key();
        const bool on = open && &x.whole(*open) == &row;
        ImGui::PushID(key.c_str());
        if (ImGui::Selectable("##row", on, 0, {0, size})) {
            wiki_go({u.at.section, u.at.group, key});
        }
        if (on && u.scroll != 0 && !ImGui::IsItemVisible()) {
            ImGui::SetScrollHereY(0.3f);
        }
        if (ImGui::IsItemVisible()) {
            const ImVec2 at = ImGui::GetItemRectMin();
            const f32 top = at.y + ImGui::GetStyle().ItemSpacing.y / 2,
                      left = at.x + (many || drawn ? size + em * 0.6f : em * 0.3f);
            if (many || drawn) {
                wiki_picture(e, row, at.x + 2, top, size);
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddCircleFilled({left + em * 0.28f, top + size * 0.04f + em * 0.55f}, em * 0.28f,
                                wiki_look(row.status).fill);
            dl->AddText({left + em * 0.9f, top + size * 0.04f}, ImGui::GetColorU32(ImGuiCol_Text),
                        row.title.c_str());
            std::string line = many ? row.section->title : std::string();
            const std::string_view text = row.text().substr(0, row.text().find('\n'));
            line += (line.empty() || text.empty() ? "" : " · ") + std::string(text);
            dl->AddText({left, top + size * 0.52f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), line.c_str());
        }
        ImGui::PopID();
    }
}

} // namespace vf::editor
