// The stages of the game (ADR-096): a column per stage with what people want on it, what can really be got
// there, and what is missing. Every change is a stages.* command.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "editor/page.h"
#include "platform/platform.h"
#include "wiki/wiki.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>

namespace vf::editor {
namespace {

using stages::kNever;
using stages::Stage;

constexpr u64 kLookNs = 1'000'000'000ull;
constexpr platform::FileFilter kStagesFilters[] = {{"VoxForge stages (*.vfstages.toml)", "toml"}};
constexpr ImU32 kBad = IM_COL32(240, 90, 80, 255), kHole = IM_COL32(245, 180, 60, 255);

} // namespace

void Editor::toggle_stages(VfEngine& e) {
    if (e.stages.shown) {
        run(e, "stages.show", R"({"show":false})");
        return;
    }
    if (!e.stages.open && !m_stages.last_path.empty() && platform::file_exists(m_stages.last_path)) {
        run(e, "stages.open", std::format("{{\"path\":{}}}", jstr(m_stages.last_path)));
    }
    run(e, "stages.show", "{}");
}

void Editor::stages_file(VfEngine& e, const std::string& path) {
    if (run(e, "stages.open", std::format("{{\"path\":{}}}", jstr(path)))) {
        run(e, "stages.show", "{}");
    }
}

void Editor::stages_add(VfEngine& e) {
    std::string id;
    for (u32 n = 1; id.empty() || e.stages.stages.find(id); ++n) {
        id = std::format("stage_{}", n);
    }
    if (e.stages.open &&
        run(e, "stages.set",
            std::format("{{\"stages\":[{{\"id\":{},\"title\":{}}}]}}", jstr(id), jstr(tr("New stage"))))) {
        e.stages.focus = id;
    }
}

void Editor::stages_page(VfEngine& e) {
    StagesUi& u = m_stages;
    StagesRuntime& r = e.stages;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("###stages", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse);
    if (r.open && platform::now_ns() >= r.next_look_ns) { // somebody may have written the files
        r.next_look_ns = platform::now_ns() + kLookNs;
        std::string ignored;
        (void)refresh_stages(e, &ignored); // r.broken tells
    }
    if (r.open && u.path != r.path) {
        u.path = u.last_path = r.path;
        ImGui::MarkIniSettingsDirty();
    }
    if (u.wiki_path != e.wiki.path) {
        u.wiki_path = e.wiki.path;
        wiki_forget_pictures();
    }
    if (ImGui::Button(tr("Back to the Editor"))) {
        toggle_stages(e);
    }
    tip(nullptr, Action::ToggleStages);
    ImGui::SameLine();
    if (ImGui::Button(e.board.open ? std::format("{}###board", e.board.setup.title).c_str()
                                   : tr("Content Board"))) {
        toggle_board(e);
    }
    tip(nullptr, Action::ToggleBoard, "board.show");
    ImGui::SameLine();
    if (ImGui::Button(tr("Encyclopedia"))) {
        toggle_wiki(e);
    }
    tip(nullptr, Action::ToggleWiki, "wiki.show");
    ImGui::SameLine();
    if (ImGui::Button(tr("Project Plan"))) {
        toggle_plan(e);
    }
    tip(nullptr, Action::TogglePlan, "plan.show");
    ImGui::SameLine(0, ImGui::GetFontSize());
    if (ImGui::Button(tr("Open..."))) {
        platform::window_file_dialog(m_window, kDialogOpenStages, false, kStagesFilters, 1, nullptr);
    }
    tip(nullptr, Action::None, "stages.open");
    if (!r.open) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", tr("The stages are the way of the player through the game: what each begins "
                                    "with and what appears on it. Open a *.vfstages.toml of the project."));
        ImGui::End();
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Add Stage"))) {
        stages_add(e);
    }
    tip(nullptr, Action::StagesAdd, "stages.set");
    const auto holes = static_cast<usize>(std::count_if(r.result.problems.begin(), r.result.problems.end(),
                                                        [](const stages::Problem& p) { return p.hole; }));
    char label[96];
    const auto count = [&](const char* text, usize n, ImU32 color) {
        ImGui::SameLine(0, ImGui::GetFontSize());
        std::snprintf(label, sizeof(label), text, n);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, n ? color : ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
    };
    count(tr("Mistakes: %zu"), r.result.problems.size() - holes, kBad);
    count(tr("Missing: %zu"), holes, kHole);
    if (!r.broken.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kBad);
        ImGui::TextWrapped("%s: %s", tr("The file has a mistake, the last good state is shown"),
                           r.broken.c_str());
        ImGui::PopStyleColor();
    }

    wiki_pictures_begin();
    u.command.clear();
    const f32 width = ImGui::GetFontSize() * 21;
    ImGui::BeginChild("##columns", ImVec2(0, 0), 0, ImGuiWindowFlags_HorizontalScrollbar);
    for (u32 i = 0; i <= r.stages.list.size(); ++i) { // the last: what cannot be got
        const bool never = i == r.stages.list.size();
        if (i != 0) {
            ImGui::SameLine();
        }
        ImGui::BeginChild(never ? "##never" : r.stages.list[i].id.c_str(), ImVec2(width, 0),
                          ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders);
        never ? stages_things(e, kNever) : stages_column(e, i);
        ImGui::EndChild();
        if (!never && r.focus == r.stages.list[i].id) {
            ImGui::SetScrollHereX(0.5f);
            r.focus.clear();
        }
    }
    ImGui::EndChild();
    wiki_pictures_end();
    ImGui::End();
    if (!u.command.empty()) { // after the lists it changes are drawn
        run(e, u.command, u.params);
    }
}

// Pictures of all that can first be got on a stage.
void Editor::stages_things(VfEngine& e, u32 stage) {
    const StagesRuntime& r = e.stages;
    const f32 size = ImGui::GetFontSize() * 2.4f;
    std::vector<std::pair<const wiki::Row*, const stages::Thing*>> list;
    for (const wiki::Row& row : e.wiki.index.rows) { // in the order of the encyclopedia
        if (row.section->id == r.stages.setup.things) {
            const auto it = r.result.things.find(row.id);
            if (it != r.result.things.end() && it->second.stage == stage) {
                list.emplace_back(&row, &it->second);
            }
        }
    }
    ImGui::SeparatorText(
        std::format("{}: {}", tr(stage == kNever ? "Cannot be got" : "Can be got"), list.size()).c_str());
    const f32 end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for (const auto& [row, thing] : list) {
        if (!first && ImGui::GetItemRectMax().x + size + 4 < end) {
            ImGui::SameLine(0, 4);
        }
        first = false;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(row->key().c_str());
        if (ImGui::InvisibleButton("##thing", {size, size})) {
            m_stages.command = "wiki.show";
            m_stages.params = std::format("{{\"entry\":{}}}", jstr(row->key()));
        }
        ImGui::PopID();
        if (ImGui::IsItemVisible()) {
            wiki_picture(e, *row, at.x, at.y, size);
        }
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(row->title.c_str());
            if (const wiki::Row* how = e.wiki.index.find(thing->how)) {
                ImGui::TextDisabled("%s: %s", how->section->title.c_str(), how->title.c_str());
            }
            for (const std::string& n : thing->needs) {
                const wiki::Row* need = e.wiki.index.find(r.stages.setup.things + "/" + n);
                ImGui::BulletText("%s", need ? need->title.c_str() : n.c_str());
            }
            ImGui::EndTooltip();
        }
    }
}

// Things or enemies people have put on a stage.
void Editor::stages_list(VfEngine& e, u32 stage, const char* title, const char* field,
                         const std::string& section, const std::vector<std::string>& list) {
    const f32 h = ImGui::GetFrameHeight();
    const std::string& id = e.stages.stages.list[stage].id;
    const auto change = [&](const char* how, const std::string& value) {
        m_stages.command = "stages.set";
        m_stages.params =
            std::format("{{\"stages\":[{{\"id\":{},\"{}{}\":[{}]}}]}}", jstr(id), how, field, jstr(value));
    };
    ImGui::SeparatorText(title);
    ImGui::PushID(field);
    for (const std::string& one : list) {
        const wiki::Row* row = e.wiki.index.find(section + "/" + one);
        const bool bad =
            std::any_of(e.stages.result.problems.begin(), e.stages.result.problems.end(), [&](const auto& p) {
                return p.stage == stage && !p.hole &&
                       (p.entry == section + "/" + one || (!row && p.about == one));
            });
        ImGui::PushID(one.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (row) {
            wiki_picture(e, *row, at.x, at.y, h);
        }
        ImGui::Dummy({h, h});
        ImGui::SameLine();
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, bad                ? kBad
                                             : row && row->data ? ImGui::GetColorU32(ImGuiCol_Text)
                                                                : ImGui::GetColorU32(ImGuiCol_TextDisabled));
        const f32 room = ImGui::GetContentRegionAvail().x - h - ImGui::GetStyle().ItemSpacing.x;
        if (ImGui::Button(row ? row->title.c_str() : one.c_str(), {std::max(20.0f, room), 0}) && row) {
            m_stages.command = "wiki.show";
            m_stages.params = std::format("{{\"entry\":{}}}", jstr(row->key()));
        }
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::SameLine();
        if (ImGui::Button("x", {h, 0})) {
            change("remove_", one);
        }
        ImGui::PopID();
    }
    std::string key;
    if (wiki_pick(e, "##add", section, &key)) {
        change("add_", key.substr(key.find('/') + 1));
    }
    ImGui::PopID();
}

void Editor::stages_column(VfEngine& e, u32 i) {
    const StagesRuntime& r = e.stages;
    const Stage& g = r.stages.list[i];
    std::string text, change;
    const auto set = [&](const std::string& fields) {
        m_stages.command = "stages.set";
        m_stages.params = std::format("{{\"stages\":[{{\"id\":{}{}}}]}}", jstr(g.id), fields);
    };
    const f32 h = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%u", i + 1);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - (h + gap) * 3);
    if (text_field("##title", g.title, 400, &text) && !text.empty()) {
        set(",\"title\":" + jstr(text));
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(i == 0);
    if (ImGui::ArrowButton("##earlier", ImGuiDir_Left)) {
        set(",\"before\":" + jstr(r.stages.list[i - 1].id));
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(i + 1 >= r.stages.list.size());
    if (ImGui::ArrowButton("##later", ImGuiDir_Right)) {
        set(",\"before\":" + jstr(i + 2 < r.stages.list.size() ? r.stages.list[i + 2].id : std::string()));
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("x", {h, 0})) {
        m_stages.command = "stages.remove";
        m_stages.params = std::format("{{\"stage\":{}}}", jstr(g.id));
    }
    tip(tr("Removes the stage. Ctrl+Z brings it back"), Action::None, "stages.remove");
    if (text_field("##goal", g.goal, 4000, &text, 3)) {
        set(",\"goal\":" + jstr(text));
    }
    for (const stages::Problem& p : r.result.problems) {
        if (p.stage == i) {
            stages::Problem said = p;
            said.what = tr(p.what.c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, p.hole ? kHole : kBad);
            ImGui::TextWrapped("%s", said.text().c_str());
            ImGui::PopStyleColor();
        }
    }
    const stages::Setup& s = r.stages.setup;
    stages_list(e, i, tr("Begins with"), "start", s.things, g.start);
    stages_list(e, i, tr("Should appear"), "things", s.things, g.things);
    if (!s.enemies.empty()) {
        stages_list(e, i, tr("New enemies"), "enemies", s.enemies, g.enemies);
    }
    if (!s.board.empty() && e.board.open) {
        ImGui::SeparatorText(e.board.setup.title.c_str());
        for (const board::Row& q : e.board.content.rows) {
            const auto it = r.result.quests.find(q.id);
            if (it != r.result.quests.end() && it->second == i &&
                ImGui::Selectable(std::format("{}##{}", q.get(e.board.setup.row.title), q.id).c_str())) {
                m_stages.command = "board.show";
                m_stages.params = std::format("{{\"row\":{}}}", jstr(q.id));
            }
        }
    }
    stages_things(e, i);
}

} // namespace vf::editor
