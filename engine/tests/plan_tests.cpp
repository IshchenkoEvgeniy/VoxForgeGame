// The project plan: file, commands, history, layout and the page of the editor (ADR-055).
#include "app/engine.h"
#include "command/commands.h"
#include "editor/editor.h"
#include "platform/platform.h"
#include "test.h"

#include <cmath>
#include <imgui.h>
#include <memory>
#include <yyjson.h>

using namespace vf;

namespace {

constexpr const char* kFile = "build/test_tmp/unit.vfplan.toml";

VfResult call(VfEngine& e, const char* name, const std::string& params, std::string* error,
              std::string* result = nullptr) {
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    error->clear();
    const VfResult r = execute_command(e, "user", name, yyjson_doc_get_root(doc), out, error);
    yyjson_doc_free(doc);
    if (result) {
        *result = out.str();
    }
    return r;
}

void file_tests(test::Runner& t) {
    t.begin("plan: file");
    plan::Plan p, back;
    std::string error;
    p.title = "Игра \"X\"";
    p.groups = {{"base", "Основа"}};
    p.cards.push_back(
        {"a", "Один", plan::Status::Done, true, "base", 10, -20, {}, {{"[x] odd \\ text", false}}, ""});
    p.cards.push_back({"b", "Два", plan::Status::Idea, false, "", 0, 0, {"a"}, {{"t", true}}, "line\nline"});
    const std::string text = plan::plan_to_toml(p);
    VF_CHECK(t, plan::parse_plan(text, "p", &back, &error) && back == p && plan::plan_to_toml(back) == text);
    const char* bad[][2] = {
        {"[[card]]\nid=\"a\"\ntitle=\"x\"\nafter=[\"z\"]", "does not exist"},
        {"[[card]]\nid=\"a\"\ntitle=\"x\"\nafter=[\"b\"]\n[[card]]\nid=\"b\"\ntitle=\"x\"\nafter=[\"a\"]",
         "circle"},
        {"[[card]]\nid=\"a\"\ntitle=\"x\"\n[[card]]\nid=\"a\"\ntitle=\"x\"", "used once"},
        {"[[card]]\nid=\"a\"\ntitle=\"x\"\nstatus=\"soon\"", "'status' is"},
        {"[[card]]\nid=\"a\"\ntitle=\"x\"\ncolour=1", "unknown key"},
        {"[[card]]\nid=\"a\"\ntitle=\"x\"\ntasks=[\"t\",\"[x] t\"]", "twice"},
        {"[[card]", "syntax"},
    };
    for (const auto& b : bad) {
        VF_CHECK(t, !plan::parse_plan(b[0], "p", &back, &error) && error.find(b[1]) != std::string::npos);
    }

    t.begin("plan: layout");
    plan::Plan big;
    big.groups = {{"g0", "0"}, {"g1", "1"}, {"g2", "2"}};
    for (i32 i = 0; i < 60; ++i) {
        plan::Card c;
        c.id = "c" + std::to_string(i);
        c.title = c.id;
        c.group = i % 7 == 0 ? "" : "g" + std::to_string(i % 3);
        if (i >= 5) {
            c.after = {"c" + std::to_string(i / 2), "c" + std::to_string(i - 5)};
        }
        big.cards.push_back(c);
    }
    VF_CHECK(t, plan::validate(big, &error));
    plan::layout(&big);
    bool apart = true, lower = true;
    for (const plan::Card& a : big.cards) {
        for (const plan::Card& b : big.cards) {
            apart = apart &&
                    (&a == &b || std::abs(a.x - b.x) >= plan::kCardW || std::abs(a.y - b.y) >= plan::kCardH);
        }
        for (const std::string& f : a.after) {
            lower = lower && (big.find(f)->group != a.group || big.find(f)->y > a.y);
        }
    }
    VF_CHECK(t, apart && lower);
    plan::Card fresh;
    fresh.id = "new";
    fresh.after = {"c0"};
    plan::place_new(big, &fresh);
    for (const plan::Card& a : big.cards) {
        apart = apart && (std::abs(a.x - fresh.x) >= plan::kCardW || std::abs(a.y - fresh.y) >= plan::kCardH);
    }
    VF_CHECK(t, apart);
}

void command_tests(test::Runner& t, VfEngine& e) {
    t.begin("plan: commands");
    std::string error, out;
    (void)platform::file_delete(kFile);
    (void)platform::dir_create_all("build/test_tmp");
    VF_CHECK(t, call(e, "plan.info", "{}", &error) != VF_OK &&
                    error.find("no plan is open") != std::string::npos);
    VF_CHECK(t, call(e, "plan.new", std::string("{\"path\":\"") + kFile + "\",\"title\":\"T\"}", &error) ==
                    VF_OK);
    VF_CHECK(
        t,
        call(
            e, "plan.set",
            R"({"groups":[{"id":"g","title":"G"}],"cards":[{"id":"a","title":"A","tasks":["one","two"],"group":"g"},{"title":"B","after":["a"]}]})",
            &error, &out) == VF_OK &&
            out.find("card-1") != std::string::npos);
    const plan::Plan& p = e.plan.plan;
    VF_CHECK(t, p.cards.size() == 2 && p.cards[1].y < p.cards[0].y);
    // An error in the second card leaves the first one alone.
    VF_CHECK(t, call(e, "plan.set", R"({"cards":[{"id":"a","title":"Z"},{"id":"a","after":["card-1"]}]})",
                     &error) != VF_OK &&
                    p.cards[0].title == "A");
    VF_CHECK(t, call(e, "plan.set", R"({"cards":[{"id":"a","done":["two"],"tasks":["two","three"]}]})",
                     &error) == VF_OK);
    VF_CHECK(t, p.cards[0].tasks.size() == 2 && p.cards[0].tasks[0].done && !p.cards[0].tasks[1].done);
    VF_CHECK(t, call(e, "plan.set", R"({"cards":[{"id":"a","tasks":["three","two"]}]})", &error) == VF_OK &&
                    p.cards[0].tasks[1].done);
    VF_CHECK(t, call(e, "plan.next", "{}", &error, &out) == VF_OK &&
                    out.find("card-1\",\"title") == std::string::npos);
    VF_CHECK(t, call(e, "plan.undo", "{}", &error) == VF_OK && p.cards[0].tasks[0].text == "two");
    VF_CHECK(t, call(e, "plan.redo", "{}", &error) == VF_OK && p.cards[0].tasks[0].text == "three");

    // Another program writes the file: taken over before the next edit, and can be undone.
    plan::Plan other = p;
    other.cards[0].title = "by hand";
    const auto write = [&](const std::string& text) {
        const u64 before = e.plan.file_time;
        u64 now = before;
        for (u32 i = 0; i < 50 && now == before; ++i) {
            platform::sleep_ns(5'000'000);
            VF_CHECK(t, platform::file_write_atomic(kFile, text, &error) &&
                            platform::file_write_time(kFile, &now));
        }
    };
    write(plan::plan_to_toml(other));
    VF_CHECK(t, call(e, "plan.set", R"({"cards":[{"id":"card-1","status":"ready"}]})", &error) == VF_OK &&
                    p.cards[0].title == "by hand" && p.cards[1].status == plan::Status::Ready);
    write("[[card]");
    VF_CHECK(t, call(e, "plan.set", R"({"cards":[{"id":"a","title":"lost"}]})", &error) != VF_OK &&
                    error.find("broken") != std::string::npos);
    VF_CHECK(t, call(e, "plan.set", R"({"cards":[{"id":"a","title":"lost"}]})", &error) != VF_OK); // still
    std::string text;
    VF_CHECK(t, platform::file_read_all(kFile, &text, 1000, &error) && text == "[[card]");
    write(plan::plan_to_toml(other));
    VF_CHECK(t, call(e, "plan.remove", R"({"cards":["a"],"groups":["g"]})", &error) == VF_OK &&
                    p.cards.size() == 1 && p.cards[0].after.empty() && p.groups.empty());
    VF_CHECK(t, call(e, "plan.undo", "{}", &error) == VF_OK && p.cards.size() == 2);
}

} // namespace

namespace vf::editor {
struct PlanTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;
    ImVec2 mouse{};
    ImVec2 origin{};

    void frame(bool down, f32 wheel = 0) {
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60;
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        if (wheel != 0) {
            io.AddMouseWheelEvent(0, wheel);
        }
        ImGui::NewFrame();
        ed.plan_page(e);
        ImGui::EndFrame();
    }
    // A point of the map on the screen (the canvas ends at the padding of the window).
    ImVec2 at(f32 x, f32 y) {
        const ImGuiStyle& st = ImGui::GetStyle();
        const bool panel = e.plan.plan.find(ed.m_plan.selected) != nullptr;
        const f32 w = 1280 - st.WindowPadding.x * 2;
        const f32 side = panel ? std::min(ImGui::GetFontSize() * 24, w * 0.5f) : 0;
        const f32 top = st.WindowPadding.y + ImGui::GetFrameHeight() + st.ItemSpacing.y;
        const f32 bottom = 720 - st.WindowPadding.y;
        return {st.WindowPadding.x + (w - side) / 2 + (x - ed.m_plan.x) * ed.m_plan.zoom,
                (top + bottom) / 2 + (y - ed.m_plan.y) * ed.m_plan.zoom};
    }
    void drag(ImVec2 from, ImVec2 to) {
        mouse = from;
        frame(false);
        frame(false);
        frame(true);
        mouse = {(from.x + to.x) / 2, (from.y + to.y) / 2};
        frame(true);
        mouse = to;
        frame(true);
        frame(true);
        frame(false);
        frame(false);
        for (u32 i = 0; i < 40; ++i) { // the next press is no double click
            frame(false);
        }
    }
    void run() {
        t.begin("plan: page by mouse");
        ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        std::string error;
        e.plan.shown = true;
        plan::Plan p;
        p.cards.push_back({"a", "A", plan::Status::Done, true, "", 0, 0, {}, {{"task", false}}, "note"});
        p.cards.push_back({"b", "B", plan::Status::Planned, false, "", 300, -200, {}, {}, ""});
        VF_CHECK(t, commit_plan(e.plan, p, &error));
        for (u32 i = 0; i < 3; ++i) {
            frame(false);
        }
        const plan::Plan& now = e.plan.plan;
        const f32 hw = plan::kCardW / 2, hh = plan::kCardH / 2;
        drag(at(hw, hh), at(hw + 100, hh + 50));
        VF_CHECK(t, ed.m_plan.selected == "a" && now.cards[0].x == 100 && now.cards[0].y == 50);
        drag(at(100 + hw, 50), at(300 + hw, -200 + hh)); // from the dot above A to B
        VF_CHECK(t, now.cards[1].after == std::vector<std::string>{"a"});
        drag(at(100 + hw, 50), at(300 + hw, -200 + hh));
        VF_CHECK(t, now.cards[1].after.empty());
        drag(at(100 + hw, 50), at(-150, -150)); // to an empty place: a new card
        VF_CHECK(t, now.cards.size() == 3 && now.cards[2].after == std::vector<std::string>{"a"} &&
                        ed.m_plan.selected == now.cards[2].id);
        // The title has the keyboard: type, then click another card.
        ImGui::GetIO().AddInputCharactersUTF8("Дом");
        frame(false);
        frame(false);
        drag(at(300 + hw, -200 + hh), at(300 + hw, -200 + hh));
        VF_CHECK(t, now.cards[2].title.find("Дом") != std::string::npos && ed.m_plan.selected == "b");
        ed.plan_action(e, Action::PlanDelete);
        VF_CHECK(t, !now.find("b"));
        ed.undo(e, false);
        VF_CHECK(t, now.find("b") != nullptr);
        const f32 zoom = ed.m_plan.zoom;
        mouse = at(0, 0);
        frame(false, 1);
        frame(false);
        const ImVec2 q = at(0, 0);
        VF_CHECK(t, ed.m_plan.zoom > zoom && std::abs(q.x - mouse.x) < 1 && std::abs(q.y - mouse.y) < 1);
        VF_CHECK(t, Editor::page_action_available(e, Action::Undo) &&
                        !Editor::page_action_available(e, Action::FileClose));
    }
};
} // namespace vf::editor

void run_plan_tests(vf::test::Runner& t) {
    file_tests(t);
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = {1280, 720};
    {
        auto e = std::make_unique<VfEngine>();
        register_plan_commands(*e);
        command_tests(t, *e);
        auto access = std::make_unique<editor::PlanTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
    (void)platform::file_delete(kFile);
}
