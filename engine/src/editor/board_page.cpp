// The board of the content (ADR-095): rows of the game's files as cards on a map per group, over the whole
// window. Every change is a board.* command, so an agent can do all of it too.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "editor/page.h"
#include "platform/platform.h"
#include "wiki/wiki.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

using board::Row;

constexpr u64 kLookNs = 1'000'000'000ull; // how often the files are looked at
constexpr f32 kUnit = 64;                 // a card on the map at zoom 1
constexpr f32 kSnap = 0.5f, kHandle = 0.12f;
constexpr platform::FileFilter kBoardFilters[] = {{"VoxForge board (*.vfboard.toml)", "toml"}};
constexpr ImU32 kStrong = IM_COL32(80, 170, 255, 255), kBad = IM_COL32(240, 90, 80, 255),
                kDraft = IM_COL32(245, 180, 60, 255);

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

bool matches(const board::Setup& s, const Row& r, const std::string& wanted) {
    return wiki::lower(r.get(s.row.title)).find(wanted) != std::string::npos ||
           r.id.find(wanted) != std::string::npos;
}

} // namespace

void Editor::toggle_board(VfEngine& e) {
    if (e.board.shown) {
        run(e, "board.show", R"({"show":false})");
        return;
    }
    if (!e.board.open && !m_board.last_path.empty() && platform::file_exists(m_board.last_path)) {
        run(e, "board.open", std::format("{{\"path\":{}}}", jstr(m_board.last_path)));
    }
    run(e, "board.show", "{}");
}

void Editor::board_file(VfEngine& e, const std::string& path) {
    if (run(e, "board.open", std::format("{{\"path\":{}}}", jstr(path)))) {
        run(e, "board.show", "{}");
    }
}

void Editor::board_go(const std::string& row) {
    m_board.next_selected = row;
    m_board.select = true;
}

void Editor::board_add(VfEngine& e, f32 x, f32 y, const std::string& after) {
    if (!e.board.content.find_group(m_board.group)) {
        return;
    }
    const auto snap = [](f32 v) { return std::round((v - 0.5f) / kSnap) * kSnap; };
    const std::string id = board::free_id(e.board.content, false, m_board.group);
    if (run(e, "board.set",
            std::format(
                "{{\"rows\":[{{\"id\":{},\"title\":{},\"group\":{},\"pos\":[{},{}],\"after\":[{}]}}]}}",
                jstr(id), jstr(tr("New card")), jstr(m_board.group), snap(x), snap(y),
                after.empty() ? std::string() : jstr(after)))) {
        board_go(id);
        m_board.edit_title = true;
    }
}

void Editor::board_add_group(VfEngine& e) {
    const std::string id = board::free_id(e.board.content, true, "group");
    if (run(e, "board.set",
            std::format("{{\"groups\":[{{\"id\":{},\"title\":{}}}]}}", jstr(id), jstr(tr("New group"))))) {
        m_board.group = id;
        m_board.fit = m_board.edit_title = true;
        board_go({});
    }
}

void Editor::board_action(VfEngine& e, Action a) {
    if (a == Action::BoardAdd) {
        if (e.board.open) {
            board_add(e, m_board.x, m_board.y, {});
        }
    } else if (a == Action::BoardDelete) {
        if (e.board.content.find(m_board.selected)) {
            run(e, "board.remove", std::format("{{\"rows\":[{}]}}", jstr(m_board.selected)));
        }
    } else if (a == Action::BoardFit) {
        m_board.fit = true;
    }
}

// The entry whose picture a card has: its own, or of the first thing it names.
const wiki::Row* Editor::board_picture(const VfEngine& e, const Row& r) const {
    const board::Setup& s = e.board.setup;
    const std::string& icon = r.get(s.row.icon);
    const wiki::Row* found = icon.empty() ? nullptr : board::entry_of(e.wiki.index, s.icons, icon);
    for (usize i = 0; !found && i < s.fields.size(); ++i) {
        if (s.fields[i].kind == board::Kind::Link && !r.get(s.fields[i].id).empty()) {
            found = board::entry_of(e.wiki.index, s.fields[i].to, r.get(s.fields[i].id));
        }
    }
    return found;
}

void Editor::board_page(VfEngine& e) {
    BoardUi& u = m_board;
    BoardRuntime& r = e.board;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("###board", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse);
    if (r.open && platform::now_ns() >= r.next_look_ns) { // somebody may have written the files
        r.next_look_ns = platform::now_ns() + kLookNs;
        std::string ignored;
        (void)refresh_board(e, &ignored); // r.broken tells
    }
    if (r.open && u.path != r.path) {
        const std::string last = r.path;
        u = {};
        u.path = u.last_path = last;
        u.settle = 3; // the bars around the page take their places
        ImGui::MarkIniSettingsDirty();
    }
    if (u.wiki_path != e.wiki.path) {
        u.wiki_path = e.wiki.path;
        wiki_forget_pictures();
    }

    if (ImGui::Button(tr("Back to the Editor"))) {
        toggle_board(e);
    }
    tip(nullptr, Action::ToggleBoard);
    ImGui::SameLine();
    if (ImGui::Button(tr("Encyclopedia"))) {
        toggle_wiki(e);
    }
    tip(nullptr, Action::ToggleWiki, "wiki.show");
    ImGui::SameLine();
    if (ImGui::Button(tr("Stages of the Game"))) {
        toggle_stages(e);
    }
    tip(nullptr, Action::ToggleStages, "stages.show");
    ImGui::SameLine();
    if (ImGui::Button(tr("Project Plan"))) {
        toggle_plan(e);
    }
    tip(nullptr, Action::TogglePlan, "plan.show");
    ImGui::SameLine(0, ImGui::GetFontSize());
    if (ImGui::Button(tr("Open..."))) {
        platform::window_file_dialog(m_window, kDialogOpenBoard, false, kBoardFilters, 1, nullptr);
    }
    tip(nullptr, Action::None, "board.open");
    if (!r.open) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s",
                           tr("A board shows rows of the game's content on maps, with arrows to what they "
                              "open. Open one: *.vfboard.toml in the folder of the project."));
        ImGui::End();
        return;
    }
    if (!r.focus.empty()) { // board.show {row | group}
        const std::string id = r.focus.substr(r.focus.find('/') + 1);
        if (const Row* row = r.focus.starts_with("row/") ? r.content.find(id) : nullptr) {
            u.group = row->get(r.setup.row.group);
            u.x = row->number(r.setup.row.pos) + 0.5f;
            u.y = row->number(r.setup.row.pos, 1) + 0.5f;
            u.fit = false;
            u.settle = 0;
            board_go(id);
        } else if (r.content.find_group(id)) {
            u.group = id;
            u.fit = true;
            board_go({});
        }
        u.problems = false;
        r.focus.clear();
    }
    if (!r.content.find_group(u.group)) {
        const auto lowest = std::min_element(
            r.content.groups.begin(), r.content.groups.end(), [&](const Row& a, const Row& b) {
                return a.number(r.setup.group.order) < b.number(r.setup.group.order);
            });
        u.group = lowest == r.content.groups.end() ? std::string() : lowest->id;
        u.fit = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Add Card"))) {
        board_action(e, Action::BoardAdd);
    }
    tip(tr("Or double click an empty place"), Action::BoardAdd, "board.set");
    ImGui::SameLine();
    if (ImGui::Button(tr("Show All"))) {
        u.fit = true;
    }
    tip(nullptr, Action::BoardFit);
    ImGui::SameLine();
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s", u.filter.c_str());
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
    if (ImGui::InputTextWithHint("##find", tr("Search"), buf, sizeof(buf))) {
        u.filter = buf;
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, r.problems.empty() ? ImGui::GetColorU32(ImGuiCol_Text) : kBad);
    char label[96];
    std::snprintf(label, sizeof(label), r.problems.empty() ? tr("No mistakes") : tr("Mistakes: %zu"),
                  r.problems.size());
    if (ImGui::Button(std::format("{}###mistakes", label).c_str())) {
        u.problems = !u.problems;
    }
    ImGui::PopStyleColor();
    tip(tr("All mistakes in one list"), Action::None, "board.check");
    const auto drafts =
        static_cast<usize>(std::count_if(r.content.rows.begin(), r.content.rows.end(), [&](auto& x) {
            return !r.setup.row.draft.empty() && x.flag(r.setup.row.draft) &&
                   x.get(r.setup.row.group) == u.group;
        }));
    if (drafts != 0) {
        ImGui::SameLine();
        std::snprintf(label, sizeof(label), tr("Accept drafts: %zu"), drafts);
        if (ImGui::Button(std::format("{}###accept", label).c_str())) {
            run(e, "board.accept", std::format("{{\"group\":{}}}", jstr(u.group)));
        }
        tip(tr("All drafts of this group go into the game"), Action::None, "board.accept");
    }
    if (!r.broken.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kBad);
        ImGui::TextWrapped("%s: %s", tr("The file has a mistake, the last good state is shown"),
                           r.broken.c_str());
        ImGui::PopStyleColor();
    }

    wiki_pictures_begin();
    const f32 em = ImGui::GetFontSize(), room = ImGui::GetContentRegionAvail().x;
    const f32 left = std::min(em * 14, room * 0.25f), right = std::min(em * 25, room * 0.45f);
    board_groups(e, left);
    ImGui::SameLine();
    board_canvas(e, std::max(50.0f, room - left - right - ImGui::GetStyle().ItemSpacing.x * 2),
                 std::max(50.0f, ImGui::GetContentRegionAvail().y));
    ImGui::SameLine();
    ImGui::BeginChild("##panel", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    // The map only notes a new choice: the panel still has to finish the text being typed.
    if (u.problems) {
        board_problems(e);
    } else if (const Row* row = r.content.find(u.selected)) {
        board_row(e, *row);
    } else if (const Row* group = r.content.find_group(u.group)) {
        board_group(e, *group);
    }
    ImGui::EndChild();
    wiki_pictures_end();
    if (u.select) {
        u.selected = u.next_selected;
        u.select = false;
    }
    ImGui::End();
}

void Editor::board_groups(VfEngine& e, f32 width) {
    BoardUi& u = m_board;
    const BoardRuntime& r = e.board;
    const board::Setup& s = r.setup;
    ImGui::BeginChild("##groups", ImVec2(width, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    std::vector<const Row*> list;
    std::vector<std::string> headings; // in the order of their first group
    for (const Row& g : r.content.groups) {
        list.push_back(&g);
    }
    std::stable_sort(list.begin(), list.end(), [&](const Row* a, const Row* b) {
        return a->number(s.group.order) < b->number(s.group.order);
    });
    for (const Row* g : list) {
        if (!contains(headings, g->get(s.group.heading))) {
            headings.push_back(g->get(s.group.heading));
        }
    }
    const std::string wanted = wiki::lower(u.filter);
    std::string go;
    for (const std::string& h : headings) {
        if (!h.empty()) {
            ImGui::SeparatorText(h.c_str());
        }
        for (const Row* g : list) {
            if (g->get(s.group.heading) != h) {
                continue;
            }
            usize n = 0, bad = 0;
            for (const Row& x : r.content.rows) {
                if (x.get(s.row.group) == g->id) {
                    n += wanted.empty() || matches(s, x, wanted);
                    bad += std::any_of(r.problems.begin(), r.problems.end(),
                                       [&](const board::Problem& p) { return p.row == x.id; });
                }
            }
            const f32 h1 = ImGui::GetFontSize() * 1.9f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable(("##" + g->id).c_str(), g->id == u.group, 0, {0, h1})) {
                go = g->id;
            }
            if (const wiki::Row* icon = g->get(s.group.icon).empty()
                                            ? nullptr
                                            : board::entry_of(e.wiki.index, s.icons, g->get(s.group.icon))) {
                wiki_picture(e, *icon, at.x + 2, at.y + 2, h1 - 4);
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const std::string count = std::format("{}", n);
            const f32 y = at.y + (h1 - ImGui::GetFontSize()) / 2,
                      end = at.x + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(count.c_str()).x;
            const ImVec4 clip(at.x, at.y, end - 6, at.y + h1);
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x + h1 + 6, y},
                        ImGui::GetColorU32(ImGuiCol_Text), g->get(s.group.title).c_str(), nullptr, 0, &clip);
            dl->AddText({end - 4, y}, bad ? kBad : ImGui::GetColorU32(ImGuiCol_TextDisabled), count.c_str());
        }
    }
    ImGui::Spacing();
    if (ImGui::Button(tr("New group"), {-1, 0})) {
        board_add_group(e);
    }
    tip(nullptr, Action::None, "board.set");
    if (!go.empty()) {
        u.group = go;
        u.fit = true;
        board_go({});
    }
    ImGui::EndChild();
}

void Editor::board_canvas(VfEngine& e, f32 width, f32 height) {
    BoardUi& u = m_board;
    const BoardRuntime& r = e.board;
    const board::Setup& s = r.setup;
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + width, at.y + height);
    ImGui::InvisibleButton("##map", {width, height},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActivated();
    std::vector<const Row*> shown;
    for (const Row& x : r.content.rows) {
        if (x.get(s.row.group) == u.group) {
            shown.push_back(&x);
        }
    }
    if (u.fit) {
        f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const Row* x : shown) {
            x0 = std::min(x0, x->number(s.row.pos));
            y0 = std::min(y0, x->number(s.row.pos, 1));
            x1 = std::max(x1, x->number(s.row.pos) + 1);
            y1 = std::max(y1, x->number(s.row.pos, 1) + 1.5f); // with the title
        }
        if (shown.empty()) {
            x0 = y0 = 0;
            x1 = y1 = 1;
        }
        u.x = (x0 + x1) / 2;
        u.y = (y0 + y1) / 2;
        u.zoom = std::clamp(std::min(width / (x1 - x0 + 2), height / (y1 - y0 + 2)) / kUnit, 0.2f,
                            1.2f * m_ui.scale());
    }
    u.fit = u.settle > 0;
    u.settle -= u.fit ? 1 : 0;
    const ImVec2 mid(at.x + width / 2, at.y + height / 2);
    u.mid_x = mid.x;
    u.mid_y = mid.y;
    if (hovered && io.MouseWheel != 0) { // about the mouse
        const f32 z = u.zoom * kUnit;
        const f32 mx = u.x + (io.MousePos.x - mid.x) / z, my = u.y + (io.MousePos.y - mid.y) / z;
        u.zoom = std::clamp(u.zoom * std::pow(1.15f, io.MouseWheel), 0.2f, 5.0f);
        u.x = mx - (io.MousePos.x - mid.x) / (u.zoom * kUnit);
        u.y = my - (io.MousePos.y - mid.y) / (u.zoom * kUnit);
    }
    const f32 z = u.zoom * kUnit;
    const f32 mx = u.x + (io.MousePos.x - mid.x) / z, my = u.y + (io.MousePos.y - mid.y) / z;
    const auto place = [&](const Row& x) {
        const bool moved = u.drag == BoardUi::Drag::Card && x.id == u.held;
        return ImVec2(x.number(s.row.pos) + (moved ? u.dx : 0), x.number(s.row.pos, 1) + (moved ? u.dy : 0));
    };
    const auto screen = [&](f32 x, f32 y) { return ImVec2(mid.x + (x - u.x) * z, mid.y + (y - u.y) * z); };

    const Row* under = nullptr;
    const Row* handle = nullptr; // the dot right of a card that an arrow is pulled from
    if (hovered || u.drag == BoardUi::Drag::Link) {
        for (const Row* x : shown) {
            const ImVec2 q = place(*x);
            under = mx >= q.x && mx <= q.x + 1 && my >= q.y && my <= q.y + 1 ? x : under;
            handle = (x->id == u.hovered || x->id == u.selected) &&
                             std::hypot(mx - q.x - 1, my - q.y - 0.5f) < kHandle * 1.8f
                         ? x
                         : handle;
        }
    }
    if (pressed) {
        ImGui::SetWindowFocus();
        u.problems = false;
        u.dx = u.dy = 0;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            u.drag = BoardUi::Drag::Pan;
        } else if (handle) {
            u.drag = BoardUi::Drag::Link;
            u.held = handle->id;
        } else if (under) {
            u.drag = BoardUi::Drag::Card;
            u.held = under->id;
            board_go(under->id);
            u.edit_title = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        } else {
            u.drag = BoardUi::Drag::Pan;
            board_go({});
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                u.drag = BoardUi::Drag::None;
                board_add(e, mx, my, {});
                return; // the rows have changed: drawn from the next frame
            }
        }
    }
    if (u.drag != BoardUi::Drag::None && !ImGui::IsItemActive()) { // released
        const BoardUi::Drag was = u.drag;
        u.drag = BoardUi::Drag::None;
        const Row* held = r.content.find(u.held);
        if (was == BoardUi::Drag::Card && held && (u.dx != 0 || u.dy != 0)) {
            run(e, "board.set",
                std::format("{{\"rows\":[{{\"id\":{},\"pos\":[{},{}]}}]}}", jstr(u.held),
                            held->number(s.row.pos) + u.dx, held->number(s.row.pos, 1) + u.dy));
            return;
        }
        if (was == BoardUi::Drag::Link && held) {
            if (!under && std::hypot(io.MouseClickedPos[0].x - io.MousePos.x,
                                     io.MouseClickedPos[0].y - io.MousePos.y) > 20) {
                board_add(e, mx, my, std::string(u.held));
            } else if (under && under->id != u.held) { // once more takes the arrow away
                run(e, "board.set",
                    std::format("{{\"rows\":[{{\"id\":{},\"{}\":[{}]}}]}}", jstr(under->id),
                                contains(under->all(s.row.after), u.held) ? "remove_after" : "add_after",
                                jstr(u.held)));
            }
            return;
        }
    }
    if (u.drag == BoardUi::Drag::Pan) {
        u.x -= io.MouseDelta.x / z;
        u.y -= io.MouseDelta.y / z;
    } else if (u.drag == BoardUi::Drag::Card) {
        const ImGuiMouseButton left = ImGuiMouseButton_Left;
        const ImVec2 d = ImGui::IsMouseDragPastThreshold(left) || u.dx != 0 || u.dy != 0
                             ? ImGui::GetMouseDragDelta(left, 0)
                             : ImVec2(0, 0);
        u.dx = std::round(d.x / z / kSnap) * kSnap;
        u.dy = std::round(d.y / z / kSnap) * kSnap;
    }
    u.hovered = under ? under->id : handle ? handle->id : std::string();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();
    dl->PushClipRect(at, end, true);
    dl->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.45f));
    const f32 thin = std::max(1.0f, 1.6f * u.zoom);
    for (const Row* x : shown) {
        const ImVec2 to = place(*x);
        const bool any = !s.row.any.empty() && x->flag(s.row.any);
        for (const std::string& id : x->all(s.row.after)) {
            const Row* o = r.content.find(id);
            if (!o) {
                continue;
            }
            const bool lit = x->id == u.selected || id == u.selected || x->id == u.hovered || id == u.hovered;
            const ImU32 color = lit ? kStrong : ImGui::GetColorU32(ImGuiCol_Text, any ? 0.3f : 0.55f);
            if (o->get(s.row.group) != u.group) { // from another map: its name
                const f32 size = std::max(9.0f, 11 * u.zoom);
                const std::string name = "< " + o->get(s.row.title);
                const f32 w = font->CalcTextSizeA(size, FLT_MAX, 0, name.c_str()).x;
                const ImVec2 b = screen(to.x, to.y + 0.2f);
                dl->AddText(font, size, {b.x - w - 4, b.y - size / 2}, color, name.c_str());
                continue;
            }
            const ImVec2 from = place(*o);
            const bool upright = std::abs(from.x - to.x) < 1;
            const bool down = to.y > from.y, onward = to.x > from.x;
            const ImVec2 a = upright ? screen(from.x + 0.5f, down ? from.y + 1 : from.y)
                                     : screen(onward ? from.x + 1 : from.x, from.y + 0.5f);
            const ImVec2 b = upright ? screen(to.x + 0.5f, down ? to.y : to.y + 1)
                                     : screen(onward ? to.x : to.x + 1, to.y + 0.5f);
            arrow(dl, a, b, upright, color, lit ? thin * 1.6f : thin);
        }
    }
    const std::string wanted = wiki::lower(u.filter);
    for (const Row* x : shown) {
        const ImVec2 q = place(*x), a = screen(q.x, q.y), b = screen(q.x + 1, q.y + 1);
        if (b.x < at.x - z || a.x > end.x + z || b.y + z < at.y || a.y > end.y) {
            continue;
        }
        const f32 alpha = wanted.empty() || matches(s, *x, wanted) ? 1.0f : 0.2f;
        const bool draft = !s.row.draft.empty() && x->flag(s.row.draft);
        const bool optional = !s.row.optional.empty() && x->flag(s.row.optional);
        const bool bad = std::any_of(r.problems.begin(), r.problems.end(),
                                     [&](const board::Problem& p) { return p.row == x->id; });
        const bool lit = x->id == u.selected || (u.drag == BoardUi::Drag::Link && under == x);
        const f32 round = z * (optional ? 0.5f : 0.12f);
        dl->AddRectFilled(a, b, faded(ImGui::GetColorU32(ImGuiCol_Button), alpha), round);
        if (const wiki::Row* icon = board_picture(e, *x)) {
            const f32 pad = z * (optional ? 0.2f : 0.12f);
            wiki_picture(e, *icon, a.x + pad, a.y + pad, z - pad * 2);
        }
        if (alpha < 1) {
            dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_WindowBg, 0.7f), round);
        }
        dl->AddRect(a, b,
                    lit     ? kStrong
                    : bad   ? faded(kBad, alpha)
                    : draft ? faded(kDraft, alpha)
                            : faded(ImGui::GetColorU32(ImGuiCol_Text), alpha * 0.4f),
                    round, lit || bad || draft ? thin * 1.8f : thin);
        const f32 size = std::round(12 * u.zoom);
        if (size >= 6) {
            const std::string title =
                draft ? std::format("{} ({})", x->get(s.row.title), tr("draft")) : x->get(s.row.title);
            const f32 wrap = z * 1.8f;
            const ImVec2 w = font->CalcTextSizeA(size, FLT_MAX, wrap, title.c_str());
            dl->AddText(font, size, {(a.x + b.x - w.x) / 2, b.y + 3 * u.zoom},
                        faded(ImGui::GetColorU32(ImGuiCol_Text), alpha), title.c_str(), nullptr, wrap);
        }
        if (x->id == u.hovered || x->id == u.selected) {
            const ImVec2 dot = screen(q.x + 1, q.y + 0.5f);
            dl->AddCircleFilled(dot, kHandle * z, handle == x ? kStrong : IM_COL32(230, 230, 235, 255));
            dl->AddCircle(dot, kHandle * z, kStrong, 0, thin);
        }
    }
    if (const Row* held = u.drag == BoardUi::Drag::Link ? r.content.find(u.held) : nullptr) {
        const ImVec2 q = place(*held);
        arrow(dl, screen(q.x + 1, q.y + 0.5f), io.MousePos, false, kStrong, thin * 1.6f);
    }
    if (shown.empty()) {
        dl->AddText({at.x + 20, at.y + 20}, ImGui::GetColorU32(ImGuiCol_Text),
                    tr("Double click to add the first card"));
    }
    dl->PopClipRect();
    if (hovered && handle && u.drag == BoardUi::Drag::None) {
        ImGui::SetTooltip("%s", tr("Drag to what this opens: another card or an empty place. To an open one "
                                   "again: the arrow goes"));
    }
}

} // namespace vf::editor
