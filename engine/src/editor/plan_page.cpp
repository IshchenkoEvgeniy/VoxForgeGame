// The Plan page (ADR-055): the map of the project over the whole window. Cards, arrows "this first"
// and frames of groups; every change is a plan.* command, so an agent can do all of it too.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "editor/page.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <unordered_map>
#include <yyjson.h>

namespace vf::editor {
namespace {

using plan::Card;
using plan::kCardH;
using plan::kCardW;
using plan::Status;

constexpr u64 kLookNs = 1'000'000'000ull; // how often the file is looked at
constexpr f32 kPad = 24, kGroupTitle = 28, kHandle = 6, kStub = 12;
constexpr platform::FileFilter kPlanFilters[] = {{"VoxForge plan (*.vfplan.toml)", "toml"}};

struct Look {
    const char* label;
    ImU32 fill, text;
};
constexpr Look kLooks[plan::kStatusCount] = {
    {"Idea", IM_COL32(38, 38, 42, 255), IM_COL32(255, 255, 255, 255)},
    {"Planned", IM_COL32(196, 48, 48, 255), IM_COL32(255, 255, 255, 255)},
    {"Ready to Start", IM_COL32(245, 140, 40, 255), IM_COL32(0, 0, 0, 255)},
    {"In Progress", IM_COL32(250, 210, 50, 255), IM_COL32(0, 0, 0, 255)},
    {"Done", IM_COL32(60, 165, 80, 255), IM_COL32(255, 255, 255, 255)},
};
const Look& look(Status s) {
    return kLooks[static_cast<usize>(s)];
}

void dashed(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 color, f32 width) {
    const f32 len = std::hypot(b.x - a.x, b.y - a.y), step = 5 * width;
    for (f32 t = 0; t < len; t += step * 1.7f) {
        const f32 e = std::min(t + step, len);
        dl->AddLine({a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len},
                    {a.x + (b.x - a.x) * e / len, a.y + (b.y - a.y) * e / len}, color, width);
    }
}

// From the card that comes first to what it opens.
void arrow(ImDrawList* dl, ImVec2 a, ImVec2 b, bool upright, ImU32 color, f32 width) {
    const f32 pull = std::max(20.0f, (upright ? std::abs(b.y - a.y) : std::abs(b.x - a.x)) * 0.45f);
    ImVec2 c1 = a, c2 = b;
    f32 dx = 0, dy = 0; // direction at the end
    if (upright) {
        dy = b.y < a.y ? -1.0f : 1.0f;
        c1.y += dy * pull;
        c2.y -= dy * pull;
    } else {
        dx = b.x < a.x ? -1.0f : 1.0f;
        c1.x += dx * pull;
        c2.x -= dx * pull;
    }
    dl->AddBezierCubic(a, c1, c2, b, color, width);
    const f32 s = width * 4;
    dl->AddTriangleFilled(b, {b.x - dx * s - dy * s * 0.5f, b.y - dy * s - dx * s * 0.5f},
                          {b.x - dx * s + dy * s * 0.5f, b.y - dy * s + dx * s * 0.5f}, color);
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

std::string lower(const std::string& s) { // Latin and Cyrillic (UTF-8)
    std::string out;
    const char *p = s.c_str(), *end = p + s.size();
    while (p < end) {
        unsigned int c = 0;
        p += std::max(1, ImTextCharFromUtf8(&c, p, end));
        c = (c >= 'A' && c <= 'Z') || (c >= 0x410 && c <= 0x42F) ? c + 32 : c == 0x401 ? 0x451 : c;
        char buf[5];
        ImTextCharToUtf8(buf, c); // ends with a zero
        out += buf;
    }
    return out;
}

} // namespace

void Editor::toggle_plan(VfEngine& e) {
    if (e.plan.shown) {
        run(e, "plan.show", R"({"show":false})");
        return;
    }
    if (!e.plan.open && !m_plan.last_path.empty() && platform::file_exists(m_plan.last_path)) {
        run(e, "plan.open", std::format("{{\"path\":{}}}", jstr(m_plan.last_path)));
    }
    run(e, "plan.show", "{}");
}

void Editor::plan_file(VfEngine& e, std::string path, bool create) {
    if (create && !path.ends_with(plan::kPlanExt)) {
        for (const std::string_view ext : {".toml", ".vfplan"}) {
            path.resize(path.ends_with(ext) ? path.size() - ext.size() : path.size());
        }
        path += plan::kPlanExt;
    }
    if (run(e, create ? "plan.new" : "plan.open",
            create ? std::format("{{\"path\":{},\"title\":{}}}", jstr(path), jstr(tr("Project Plan")))
                   : std::format("{{\"path\":{}}}", jstr(path)))) {
        run(e, "plan.show", "{}");
    }
}

// `fields`: more fields of the card, each with a comma before it.
bool Editor::plan_edit(VfEngine& e, const std::string& card, const std::string& fields) {
    return run(e, "plan.set", std::format("{{\"cards\":[{{\"id\":{}{}}}]}}", jstr(card), fields));
}

void Editor::plan_add(VfEngine& e, f32 x, f32 y, const std::string& after) {
    std::string group;
    if (const Card* first = e.plan.plan.find(after)) {
        group = first->group;
    } else {
        for (const PlanUi::Frame& f : m_plan.frames) { // the frame it is dropped into
            group = x > f.x0 && x < f.x1 && y > f.y0 && y < f.y1 ? f.id : group;
        }
    }
    std::string result;
    if (!run(e, "plan.set",
             std::format("{{\"cards\":[{{\"title\":{},\"pos\":[{},{}],\"group\":{},\"after\":[{}]}}]}}",
                         jstr(tr("New card")), std::round((x - kCardW / 2) / 10) * 10,
                         std::round((y - kCardH / 2) / 10) * 10, jstr(group),
                         after.empty() ? std::string() : jstr(after)),
             &result)) {
        return;
    }
    yyjson_doc* doc = yyjson_read(result.data(), result.size(), 0);
    if (const char* id =
            yyjson_get_str(yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(doc), "created"), 0))) {
        m_plan.next_selected = id;
        m_plan.select = m_plan.edit_title = true;
    }
    yyjson_doc_free(doc);
}

void Editor::plan_action(VfEngine& e, Action a) {
    if (a == Action::PlanAdd) {
        if (e.plan.open) {
            plan_add(e, m_plan.x, m_plan.y, {});
        }
    } else if (a == Action::PlanDelete) {
        if (e.plan.plan.find(m_plan.selected)) {
            run(e, "plan.remove", std::format("{{\"cards\":[{}]}}", jstr(m_plan.selected)));
        }
    } else if (a == Action::PlanFit) {
        m_plan.fit = true;
    }
}

void Editor::plan_page(VfEngine& e) {
    PlanUi& u = m_plan;
    PlanRuntime& r = e.plan;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("###plan", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse);
    if (r.open && platform::now_ns() >= r.next_look_ns) { // somebody may have written the file
        r.next_look_ns = platform::now_ns() + kLookNs;
        std::string ignored;
        (void)refresh_plan(r, &ignored); // r.broken tells
    }
    if (r.open && u.path != r.path) {
        u.path = u.last_path = r.path;
        u.fit = true;
        u.settle = 3; // the bars around the page take their places
        u.selected.clear();
        u.drag = PlanUi::Drag::None;
        ImGui::MarkIniSettingsDirty();
    }

    if (ImGui::Button(tr("Back to the Editor"))) {
        toggle_plan(e);
    }
    tip(nullptr, Action::TogglePlan);
    ImGui::SameLine();
    if (ImGui::Button(tr("Encyclopedia"))) {
        toggle_wiki(e);
    }
    tip(nullptr, Action::ToggleWiki, "wiki.show");
    ImGui::SameLine(0, ImGui::GetFontSize());
    if (ImGui::Button(tr("Open..."))) {
        platform::window_file_dialog(m_window, kDialogOpenPlan, false, kPlanFilters, 1, nullptr);
    }
    tip(nullptr, Action::None, "plan.open");
    ImGui::SameLine();
    if (ImGui::Button(tr("New Plan..."))) {
        platform::window_file_dialog(m_window, kDialogNewPlan, true, kPlanFilters, 1, "plan.vfplan.toml");
    }
    tip(nullptr, Action::None, "plan.new");
    if (r.open) {
        ImGui::SameLine();
        if (ImGui::Button(tr("Add Card"))) {
            plan_action(e, Action::PlanAdd);
        }
        tip(tr("Or double click an empty place"), Action::PlanAdd, "plan.set");
        ImGui::SameLine();
        if (ImGui::Button(tr("Arrange"))) {
            run(e, "plan.layout", "{}");
            u.fit = true;
        }
        tip(tr("Places all cards anew: what comes first is lower. Ctrl+Z takes it back"), Action::None,
            "plan.layout");
        ImGui::SameLine();
        if (ImGui::Button(tr("Show All"))) {
            u.fit = true;
        }
        tip(nullptr, Action::PlanFit);
        ImGui::SameLine();
        ImGui::Checkbox(tr("All Arrows"), &u.all_links);
        tip(tr("Also the arrows between groups. Without it they show for the card under the mouse and the "
               "chosen one"),
            Action::None);
        ImGui::SameLine();
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s", u.filter.c_str());
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
        if (ImGui::InputTextWithHint("##find", tr("Search"), buf, sizeof(buf))) {
            u.filter = buf;
        }
        usize count[plan::kStatusCount] = {};
        for (const Card& c : r.plan.cards) {
            ++count[static_cast<usize>(c.status)];
        }
        for (usize i = 0; i < plan::kStatusCount; ++i) { // the legend
            ImGui::SameLine(0, ImGui::GetFontSize() * 0.6f);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const f32 h = ImGui::GetFrameHeight(), box = ImGui::GetFontSize() * 0.8f;
            const ImVec2 a(at.x, at.y + (h - box) / 2), b(at.x + box, at.y + (h + box) / 2);
            ImGui::GetWindowDrawList()->AddRectFilled(a, b, kLooks[i].fill, 4);
            ImGui::GetWindowDrawList()->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_TextDisabled), 4);
            ImGui::Dummy({box, h});
            ImGui::SameLine(0, 4);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s %zu", tr(kLooks[i].label), count[i]);
        }
    }
    if (!r.open) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", tr("A plan is a map of what to make: cards with a status and tasks, and "
                                    "arrows from what comes first to what it opens. Open or start one."));
        ImGui::End();
        return;
    }
    if (!r.broken.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 90, 80, 255));
        ImGui::TextWrapped("%s: %s", tr("The file has a mistake, the last good plan is shown"),
                           r.broken.c_str());
        ImGui::PopStyleColor();
    }

    const Card* chosen = r.plan.find(u.selected);
    const f32 side =
        chosen ? std::min(ImGui::GetFontSize() * 24, ImGui::GetContentRegionAvail().x * 0.5f) : 0;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    plan_canvas(e, std::max(50.0f, avail.x - side), std::max(50.0f, avail.y));
    // The canvas only notes a new choice: the panel still has to finish the text being typed.
    if (!u.selected.empty() && r.plan.find(u.selected) && side > 0) {
        ImGui::SameLine();
        ImGui::BeginChild("##card", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
        plan_card(e);
        ImGui::EndChild();
    }
    if (u.select) {
        u.selected = u.next_selected;
        u.select = false;
    }
    ImGui::End();
}

void Editor::plan_canvas(VfEngine& e, f32 width, f32 height) {
    PlanUi& u = m_plan;
    const plan::Plan& p = e.plan.plan;
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 at = ImGui::GetCursorScreenPos(), end(at.x + width, at.y + height);
    ImGui::InvisibleButton("##map", {width, height},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActivated();

    if (u.fit && !p.cards.empty()) {
        f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const Card& c : p.cards) {
            x0 = std::min(x0, c.x);
            y0 = std::min(y0, c.y - kGroupTitle);
            x1 = std::max(x1, c.x + kCardW);
            y1 = std::max(y1, c.y + kCardH);
        }
        u.x = (x0 + x1) / 2;
        u.y = (y0 + y1) / 2;
        u.zoom =
            std::clamp(std::min(width / (x1 - x0 + 80), height / (y1 - y0 + 80)), 0.1f, 1.2f * m_ui.scale());
    }
    u.fit = u.settle > 0;
    u.settle -= u.fit ? 1 : 0;
    if (!e.plan.focus.empty()) { // plan.show {card}
        if (const Card* c = p.find(e.plan.focus)) {
            u.x = c->x + kCardW / 2;
            u.y = c->y + kCardH / 2;
            u.zoom = std::max(u.zoom, 0.8f * m_ui.scale());
            u.next_selected = c->id;
            u.select = true;
        }
        e.plan.focus.clear();
    }
    const ImVec2 mid(at.x + width / 2, at.y + height / 2);
    if (hovered && io.MouseWheel != 0) { // about the mouse
        const f32 mx = u.x + (io.MousePos.x - mid.x) / u.zoom, my = u.y + (io.MousePos.y - mid.y) / u.zoom;
        u.zoom = std::clamp(u.zoom * std::pow(1.15f, io.MouseWheel), 0.1f, 4.0f);
        u.x = mx - (io.MousePos.x - mid.x) / u.zoom;
        u.y = my - (io.MousePos.y - mid.y) / u.zoom;
    }
    const f32 z = u.zoom;
    const auto sx = [&](f32 x) { return mid.x + (x - u.x) * z; };
    const auto sy = [&](f32 y) { return mid.y + (y - u.y) * z; };
    const f32 mx = u.x + (io.MousePos.x - mid.x) / z, my = u.y + (io.MousePos.y - mid.y) / z;

    // Where the cards are now, with those being dragged.
    std::unordered_map<std::string_view, ImVec2> place;
    place.reserve(p.cards.size());
    for (const Card& c : p.cards) {
        const bool moved = u.drag == PlanUi::Drag::Cards && contains(u.dragged, c.id);
        place.emplace(c.id, ImVec2(c.x + (moved ? u.dx : 0), c.y + (moved ? u.dy : 0)));
    }
    u.frames.clear();
    for (const plan::Group& g : p.groups) {
        PlanUi::Frame f{g.id, 1e9f, 1e9f, -1e9f, -1e9f};
        for (const Card& c : p.cards) {
            if (c.group == g.id) {
                const ImVec2 q = place[c.id];
                f.x0 = std::min(f.x0, q.x - kPad);
                f.y0 = std::min(f.y0, q.y - kPad - kGroupTitle);
                f.x1 = std::max(f.x1, q.x + kCardW + kPad);
                f.y1 = std::max(f.y1, q.y + kCardH + kPad);
            }
        }
        if (f.x1 > f.x0) {
            u.frames.push_back(std::move(f));
        }
    }
    const Card* under = nullptr;
    const Card* handle = nullptr; // the dot above a card that an arrow is pulled from
    if (hovered || u.drag == PlanUi::Drag::Link) {
        for (const Card& c : p.cards) { // the last drawn is on top
            const ImVec2 q = place[c.id];
            if (mx >= q.x && mx <= q.x + kCardW && my >= q.y && my <= q.y + kCardH) {
                under = &c;
            }
            if ((c.id == u.hovered || c.id == u.selected) &&
                std::hypot(mx - q.x - kCardW / 2, my - q.y) < kHandle * 1.8f) {
                handle = &c;
            }
        }
    }

    if (pressed) {
        ImGui::SetWindowFocus();
        u.dx = u.dy = 0;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            u.drag = PlanUi::Drag::Pan;
        } else if (handle) {
            u.drag = PlanUi::Drag::Link;
            u.link = handle->id;
        } else if (under) {
            u.drag = PlanUi::Drag::Cards;
            u.dragged = {under->id};
            u.next_selected = under->id;
            u.select = true;
            u.edit_title = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        } else {
            u.drag = PlanUi::Drag::Pan;
            u.next_selected.clear();
            u.select = true;
            for (const PlanUi::Frame& f : u.frames) { // by its title a frame moves with its cards
                if (mx > f.x0 && mx < f.x1 && my > f.y0 && my < f.y0 + kGroupTitle) {
                    u.drag = PlanUi::Drag::Cards;
                    u.dragged.clear();
                    for (const Card& c : p.cards) {
                        if (c.group == f.id) {
                            u.dragged.push_back(c.id);
                        }
                    }
                }
            }
            if (u.drag == PlanUi::Drag::Pan && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                u.drag = PlanUi::Drag::None;
                plan_add(e, mx, my, {});
                return; // the plan has changed: drawn from the next frame
            }
        }
    }
    if (u.drag != PlanUi::Drag::None && !ImGui::IsItemActive()) { // released
        const PlanUi::Drag was = u.drag;
        u.drag = PlanUi::Drag::None;
        if (was == PlanUi::Drag::Cards && (u.dx != 0 || u.dy != 0)) {
            std::string cards;
            for (const std::string& id : u.dragged) {
                if (const Card* c = p.find(id)) {
                    cards += std::format("{}{{\"id\":{},\"pos\":[{},{}]}}", cards.empty() ? "" : ",",
                                         jstr(id), c->x + u.dx, c->y + u.dy);
                }
            }
            run(e, "plan.set", std::format("{{\"cards\":[{}]}}", cards));
            return;
        }
        if (was == PlanUi::Drag::Link && p.find(u.link)) {
            if (!under && std::hypot(io.MouseClickedPos[0].x - io.MousePos.x,
                                     io.MouseClickedPos[0].y - io.MousePos.y) > 20) {
                plan_add(e, mx, my, u.link);
            } else if (under && under->id != u.link) { // once more takes the arrow away
                plan_edit(e, under->id,
                          std::format(",\"{}\":[{}]",
                                      contains(under->after, u.link) ? "remove_after" : "add_after",
                                      jstr(u.link)));
            }
            return;
        }
    }
    if (u.drag == PlanUi::Drag::Pan) {
        u.x -= io.MouseDelta.x / z;
        u.y -= io.MouseDelta.y / z;
    } else if (u.drag == PlanUi::Drag::Cards) {
        const ImGuiMouseButton left = ImGuiMouseButton_Left;
        const ImVec2 d = ImGui::IsMouseDragPastThreshold(left) || u.dx != 0 || u.dy != 0
                             ? ImGui::GetMouseDragDelta(left, 0)
                             : ImVec2(0, 0);
        u.dx = std::round(d.x / z / 10) * 10;
        u.dy = std::round(d.y / z / 10) * 10;
    }
    u.hovered = under ? under->id : handle ? handle->id : std::string();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(at, end, true);
    dl->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.45f));
    const ImU32 line = ImGui::GetColorU32(ImGuiCol_Text, 0.55f),
                faint = ImGui::GetColorU32(ImGuiCol_Text, 0.12f), strong = IM_COL32(80, 170, 255, 255);
    ImFont* font = ImGui::GetFont();
    const f32 width1 = std::max(1.0f, 1.8f * z);
    for (const PlanUi::Frame& f : u.frames) {
        const ImVec2 a(sx(f.x0), sy(f.y0)), b(sx(f.x1), sy(f.y1));
        dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_Text, 0.05f), 14 * z);
        dl->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Text, 0.2f), 14 * z, width1 * 0.7f);
        const f32 size = std::round(std::clamp(17 * z, 11.0f, 40.0f)); // readable from far away
        dl->AddText(font, size, {a.x + 12 * z, a.y + 6 * z}, ImGui::GetColorU32(ImGuiCol_Text),
                    p.find_group(f.id)->title.c_str());
    }
    for (const Card& c : p.cards) {
        const ImVec2 to = place[c.id];
        for (const std::string& id : c.after) {
            const ImVec2 from = place[id];
            const bool upright = std::abs(from.y - to.y) > kCardH;
            const bool up = to.y<from.y, right = to.x> from.x;
            const ImVec2 a = upright ? ImVec2(from.x + kCardW / 2, up ? from.y : from.y + kCardH)
                                     : ImVec2(right ? from.x + kCardW : from.x, from.y + kCardH / 2);
            const ImVec2 b = upright ? ImVec2(to.x + kCardW / 2, up ? to.y + kCardH : to.y)
                                     : ImVec2(right ? to.x : to.x + kCardW, to.y + kCardH / 2);
            const bool lit = (!u.selected.empty() && (c.id == u.selected || id == u.selected)) ||
                             (!u.hovered.empty() && (c.id == u.hovered || id == u.hovered));
            // Between groups they cross the whole map: hidden until one of their cards is asked about.
            // A short stub at both cards tells that there is more.
            const bool far = p.find(id)->group != c.group;
            if (far && !lit && !u.all_links) {
                const f32 x0 = sx(from.x + kCardW * 0.8f), x1 = sx(to.x + kCardW * 0.2f);
                dl->AddLine({x0, sy(from.y - kStub)}, {x0, sy(from.y)}, line, width1);
                dl->AddLine({x1, sy(to.y + kCardH)}, {x1, sy(to.y + kCardH + kStub)}, line, width1);
                continue;
            }
            arrow(dl, {sx(a.x), sy(a.y)}, {sx(b.x), sy(b.y)}, upright,
                  lit   ? strong
                  : far ? faint
                        : line,
                  lit ? width1 * 1.6f : width1);
        }
    }
    const std::string wanted = lower(u.filter);
    for (const Card& c : p.cards) {
        const ImVec2 q = place[c.id];
        const ImVec2 a(sx(q.x), sy(q.y)), b(sx(q.x + kCardW), sy(q.y + kCardH));
        if (b.x < at.x || a.x > end.x || b.y < at.y || a.y > end.y) {
            continue;
        }
        const bool match = wanted.empty() || lower(c.title).find(wanted) != std::string::npos ||
                           c.id.find(wanted) != std::string::npos;
        const f32 alpha = match ? 1.0f : 0.2f;
        const Look& l = look(c.status);
        const f32 round = 18 * z;
        dl->AddRectFilled(a, b, faded(l.fill, alpha), round);
        if (c.foundation) { // a dashed frame around it
            const f32 g = 6 * z;
            const ImU32 green = faded(IM_COL32(80, 200, 110, 255), alpha);
            dashed(dl, {a.x - g, a.y - g}, {b.x + g, a.y - g}, green, width1);
            dashed(dl, {b.x + g, a.y - g}, {b.x + g, b.y + g}, green, width1);
            dashed(dl, {b.x + g, b.y + g}, {a.x - g, b.y + g}, green, width1);
            dashed(dl, {a.x - g, b.y + g}, {a.x - g, a.y - g}, green, width1);
        }
        const bool lit = c.id == u.selected || (u.drag == PlanUi::Drag::Link && under == &c);
        dl->AddRect(a, b, lit ? strong : faded(ImGui::GetColorU32(ImGuiCol_Text), alpha * 0.35f), round,
                    lit ? width1 * 2 : width1 * 0.7f);
        const f32 size = std::round(17 * z);
        if (size >= 4) {
            usize done = 0;
            for (const plan::Task& t : c.tasks) {
                done += t.done;
            }
            const f32 inner = (kCardW - 16) * z, foot = c.tasks.empty() ? 0 : 13 * z;
            const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, inner, c.title.c_str());
            const ImVec4 clip(a.x, a.y, b.x, b.y - foot);
            const ImVec2 pos((a.x + b.x - std::min(text.x, inner)) / 2,
                             std::max(a.y + 3 * z, (a.y + b.y - foot - text.y) / 2));
            dl->AddText(font, size, pos, faded(l.text, alpha), c.title.c_str(), nullptr, inner, &clip);
            if (!c.tasks.empty()) {
                const f32 part = static_cast<f32>(done) / static_cast<f32>(c.tasks.size());
                const f32 x0 = a.x + 18 * z, x1 = b.x - 52 * z, y = b.y - 10 * z;
                dl->AddLine({x0, y}, {x1, y}, faded(l.text, alpha * 0.3f), 3 * z);
                if (part > 0) {
                    dl->AddLine({x0, y}, {x0 + (x1 - x0) * part, y}, faded(l.text, alpha), 3 * z);
                }
                dl->AddText(font, std::max(4.0f, std::round(11 * z)), {x1 + 7 * z, y - 7 * z},
                            faded(l.text, alpha), std::format("{}/{}", done, c.tasks.size()).c_str());
            }
        }
        if (c.id == u.hovered || c.id == u.selected) {
            const ImVec2 dot((a.x + b.x) / 2, a.y);
            dl->AddCircleFilled(dot, kHandle * z, handle == &c ? strong : IM_COL32(230, 230, 235, 255));
            dl->AddCircle(dot, kHandle * z, strong, 0, width1);
        }
    }
    if (u.drag == PlanUi::Drag::Link && place.contains(u.link)) {
        const ImVec2 q = place[u.link];
        arrow(dl, {sx(q.x + kCardW / 2), sy(q.y)}, io.MousePos, true, strong, width1 * 1.6f);
    }
    if (p.cards.empty()) {
        dl->AddText({at.x + 20, at.y + 20}, ImGui::GetColorU32(ImGuiCol_Text),
                    tr("Double click to add the first card"));
    }
    dl->PopClipRect();
    if (hovered && handle && u.drag == PlanUi::Drag::None) {
        ImGui::SetTooltip("%s", tr("Drag to what this opens: another card or an empty place"));
    }
}

// The panel of the chosen card. At most one command per frame: it may move the cards in memory.
void Editor::plan_card(VfEngine& e) {
    PlanUi& u = m_plan;
    const plan::Plan& p = e.plan.plan;
    const Card& c = *p.find(u.selected);
    std::string text, change; // fields for plan.set
    std::string command, params, go;
    ImGui::PushID(c.id.c_str());

    ImGui::SetNextItemWidth(-1);
    if (u.edit_title && !u.select) { // not in the panel of the card before it
        ImGui::SetKeyboardFocusHere();
        u.edit_title = false;
    }
    if (text_field("##title", c.title, plan::kMaxTitle * 2, &text)) {
        change = ",\"title\":" + jstr(text);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    for (usize i = 0; i < plan::kStatusCount; ++i) {
        const bool on = static_cast<usize>(c.status) == i;
        ImGui::PushStyleColor(ImGuiCol_Button, on ? kLooks[i].fill : faded(kLooks[i].fill, 0.35f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, faded(kLooks[i].fill, 0.8f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, kLooks[i].fill);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? kLooks[i].text : ImGui::GetColorU32(ImGuiCol_Text));
        const f32 w = ImGui::CalcTextSize(tr(kLooks[i].label)).x + ImGui::GetStyle().FramePadding.x * 2;
        if (i != 0) {
            ImGui::SameLine(0, 4);
            if (ImGui::GetContentRegionAvail().x < w) {
                ImGui::NewLine();
            }
        }
        if (ImGui::Button(tr(kLooks[i].label)) && !on) {
            change = std::format(",\"status\":\"{}\"", plan::status_name(static_cast<Status>(i)));
        }
        ImGui::PopStyleColor(4);
    }
    ImGui::PopStyleVar();
    if (const auto wait = plan::blockers(p, c); !wait.empty() && c.status != Status::Done) {
        std::string list;
        for (const Card* w : wait) {
            list += list.empty() ? "" : ", ";
            list += w->title;
        }
        ImGui::TextWrapped("%s: %s", tr("Not done before it"), list.c_str());
    }

    ImGui::SeparatorText(tr("Tasks"));
    for (usize i = 0; i < c.tasks.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        bool done = c.tasks[i].done;
        const std::string name = jstr(c.tasks[i].text);
        if (ImGui::Checkbox("##done", &done)) {
            change = std::format(",\"{}\":[{}]", done ? "done" : "undone", name);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        if (text_field("##text", c.tasks[i].text, 2000, &text)) {
            std::string all;
            for (usize k = 0; k < c.tasks.size(); ++k) {
                all += (k != 0 ? "," : "") + jstr(k == i ? text : c.tasks[k].text);
            }
            change = ",\"tasks\":[" + all + "]"; // the ticks of the others stay
            if (c.tasks[i].done && !text.empty()) {
                change += ",\"done\":[" + jstr(text) + "]";
            }
            if (text.empty()) { // cleared: the task goes
                change = ",\"remove_tasks\":[" + name + "]";
            }
        }
        if (ImGui::IsItemHovered() &&
            ImGui::CalcTextSize(c.tasks[i].text.c_str()).x > ImGui::GetItemRectSize().x) {
            ImGui::SetTooltip("%s", c.tasks[i].text.c_str());
        }
        ImGui::SameLine();
        if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
            change = ",\"remove_tasks\":[" + name + "]";
        }
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##add", tr("New task, Enter adds it"), u.task, sizeof(u.task),
                                 ImGuiInputTextFlags_EnterReturnsTrue) &&
        u.task[0]) {
        change = ",\"add_tasks\":[" + jstr(u.task) + "]";
        u.task[0] = '\0';
        ImGui::SetKeyboardFocusHere(-1);
    }

    ImGui::SeparatorText(tr("Notes"));
    if (text_field("##notes", c.notes, plan::kMaxNotes, &text, 9)) {
        change = ",\"notes\":" + jstr(text);
    }

    ImGui::SeparatorText(tr("Links"));
    for (const std::string& id : c.after) {
        const Card* o = p.find(id);
        ImGui::PushID(id.c_str());
        if (ImGui::Button("x", {ImGui::GetFrameHeight(), 0})) {
            change = ",\"remove_after\":[" + jstr(id) + "]";
        }
        ImGui::SameLine();
        if (ImGui::Selectable(std::format("{}: {}", tr("After"), o->title).c_str())) {
            go = id;
        }
        ImGui::PopID();
    }
    for (const Card& o : p.cards) {
        if (contains(o.after, c.id)) {
            ImGui::PushID(o.id.c_str());
            if (ImGui::Selectable(std::format("{}: {}", tr("Opens"), o.title).c_str())) {
                go = o.id;
            }
            ImGui::PopID();
        }
    }
    if (ImGui::BeginCombo("##after", tr("Comes after..."))) {
        for (const Card& o : p.cards) {
            if (o.id != c.id && !contains(o.after, c.id) && !contains(c.after, o.id) &&
                ImGui::Selectable(std::format("{}##{}", o.title, o.id).c_str())) {
                change = ",\"add_after\":[" + jstr(o.id) + "]";
            }
        }
        ImGui::EndCombo();
    }

    bool told = false;
    for (const wiki::Row& row : e.wiki.index.rows) { // the encyclopedia, if it is open too
        if (row.entry && contains(row.entry->cards, c.id)) {
            if (!told) {
                ImGui::SeparatorText(tr("Encyclopedia"));
                told = true;
            }
            if (ImGui::Selectable(
                    std::format("{}: {}##{}", row.section->title, row.title, row.key()).c_str())) {
                command = "wiki.show";
                params = std::format("{{\"entry\":{}}}", jstr(row.key()));
            }
        }
    }

    ImGui::SeparatorText(tr("Group"));
    const plan::Group* group = p.find_group(c.group);
    if (ImGui::BeginCombo("##group", group ? group->title.c_str() : "-")) {
        if (ImGui::Selectable("-", !group)) {
            change = ",\"group\":\"\"";
        }
        for (const plan::Group& g : p.groups) {
            if (ImGui::Selectable(std::format("{}##{}", g.title, g.id).c_str(), &g == group)) {
                change = ",\"group\":" + jstr(g.id);
            }
        }
        if (ImGui::Selectable(tr("New group"))) {
            std::string id;
            for (u32 n = 1; id.empty() || p.find_group(id); ++n) {
                id = std::format("group-{}", n);
            }
            command = "plan.set";
            params = std::format(
                "{{\"groups\":[{{\"id\":{0},\"title\":{1}}}],\"cards\":[{{\"id\":{2},\"group\":{0}}}]}}",
                jstr(id), jstr(tr("New group")), jstr(c.id));
        }
        ImGui::EndCombo();
    }
    if (group) {
        ImGui::PushID(group->id.c_str());
        if (text_field(tr("Name"), group->title, plan::kMaxTitle, &text) && !text.empty()) {
            command = "plan.set";
            params = std::format("{{\"groups\":[{{\"id\":{},\"title\":{}}}]}}", jstr(group->id), jstr(text));
        }
        ImGui::PopID();
    }
    bool foundation = c.foundation;
    if (ImGui::Checkbox(tr("Foundation: much stands on it"), &foundation)) {
        change = std::format(",\"foundation\":{}", foundation);
    }
    ImGui::TextDisabled("id: %s", c.id.c_str()); // the name agents use
    ImGui::Spacing();
    if (ImGui::Button(tr("Delete Card"))) {
        command = "plan.remove";
        params = std::format("{{\"cards\":[{}]}}", jstr(c.id));
    }
    tip(tr("With its arrows. Ctrl+Z brings it back"), Action::PlanDelete, "plan.remove");
    ImGui::PopID();

    if (!go.empty()) {
        e.plan.focus = go;
    }
    if (!change.empty()) {
        plan_edit(e, std::string(c.id), change);
    } else if (!command.empty()) {
        run(e, command, params);
    }
}

} // namespace vf::editor
