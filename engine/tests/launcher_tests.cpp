// The launcher: its file, output, processes, commands and the window (ADR-060).
#include "app/engine.h"
#include "command/commands.h"
#include "editor/launcher_window.h"
#include "platform/platform.h"
#include "test.h"

#include <imgui.h>
#include <memory>
#include <yyjson.h>

namespace vf::editor {
struct LauncherTestAccess {
    static void run(test::Runner& t, VfEngine& e) {
        LauncherWindow w;
        ImGuiIO& io = ImGui::GetIO();
        const auto frame = [&](ImVec2 mouse, bool down) {
            io.AddMousePosEvent(mouse.x, mouse.y);
            io.AddMouseButtonEvent(0, down);
            ImGui::NewFrame();
            w.draw(e);
            ImGui::EndFrame();
        };
        const auto click = [&](ImVec2 at) {
            frame(at, false);
            frame(at, false);
            frame(at, true);
            frame(at, false);
            frame(at, false);
        };
        frame({0, 0}, false);
        // The button of the first card: at its bottom left.
        const f32 em = ImGui::GetFontSize(), bar = ImGui::GetTextLineHeightWithSpacing();
        const ImVec2 button{30, 8 + bar + em * 6.6f - 18};
        click(button);
        VF_CHECK(t, e.launcher.runs[0].state != LauncherRuntime::State::Idle);
        VF_CHECK(t, w.m_shown == 0 && w.m_error.empty());
        for (int i = 0; i < 500 && e.launcher.runs[0].process; ++i) {
            platform::sleep_ns(10'000'000);
            frame({0, 0}, false);
        }
        VF_CHECK(t, e.launcher.runs[0].state == LauncherRuntime::State::Done);
        w.m_read_ns = 0;
        frame({0, 0}, false);
        VF_CHECK(t, !w.m_lines.empty() && w.m_lines[0] == "hello world");
        // What fails shows its output by itself.
        std::string error;
        VF_CHECK(t, launcher_run(e.launcher, 1, &error));
        for (int i = 0; i < 500 && e.launcher.runs[1].process; ++i) {
            platform::sleep_ns(10'000'000);
            frame({0, 0}, false);
        }
        frame({0, 0}, false);
        VF_CHECK(t, w.m_shown == 1);
    }
};
} // namespace vf::editor

namespace {

using namespace vf;
using State = LauncherRuntime::State;

constexpr const char* kFile = "build/test_tmp/launcher/t.vflaunch.toml";
constexpr const char* kText = R"(
title = "Test"
[[group]]
id = "g"
title = "Group"
[[item]]
id = "hello"
title = "Hello"
group = "g"
command = ["cmd", "/c", "echo hello world"]
[[item]]
id = "fails"
title = "Fails"
group = "g"
command = ["cmd", "/c", "exit 3"]
[[item]]
id = "long"
title = "Long"
group = "g"
command = ["cmd", "/c", "ping -n 60 127.0.0.1"]
alone = "x"
[[item]]
id = "other"
title = "Other"
group = "g"
command = ["cmd", "/c", "echo 1"]
alone = "x"
[[item]]
id = "missing"
title = "Missing"
group = "g"
command = ["no_such_program_vf"]
)";

void file_tests(test::Runner& t) {
    t.begin("launcher: file");
    launcher::Board b;
    std::string error;
    VF_CHECK(t, launcher::parse_board(kText, "t", &b, &error));
    VF_CHECK(t, b.title == "Test" && b.items.size() == 5 && b.find("long") && !b.find("nope"));
    const auto bad = [&](const char* item, const char* expect) {
        const std::string text = std::string("[[group]]\nid = \"g\"\ntitle = \"G\"\n[[item]]\n") + item;
        launcher::Board out;
        error.clear();
        VF_CHECK(t, !launcher::parse_board(text, "bad", &out, &error));
        VF_CHECK(t, error.find(expect) != std::string::npos);
    };
    bad("id = \"a\"\ntitle = \"A\"\ngroup = \"g\"\n", "either 'command' or 'open'");
    bad("id = \"a\"\ntitle = \"A\"\ngroup = \"g\"\ncommand = [\"x\"]\nopen = \"y\"\n", "either");
    bad("id = \"a\"\ntitle = \"A\"\ngroup = \"q\"\ncommand = [\"x\"]\n", "unknown group");
    bad("id = \"../a\"\ntitle = \"A\"\ngroup = \"g\"\ncommand = [\"x\"]\n", "'id'"); // it names the log file
    bad("id = \"a\"\ntitle = \"A\"\ngroup = \"g\"\ncomand = [\"x\"]\n", "unknown key");

    t.begin("launcher: output");
    const auto lines = launcher::log_lines("cut off\n\x1b[32mgreen\x1b[0m\r\n10%\r100%\nb\xff"
                                           "d\n",
                                           10, true);
    VF_CHECK(t, lines.size() == 3 && lines[0] == "green" && lines[1] == "100%" && lines[2] == "b?d");
    VF_CHECK(t, launcher::log_lines("1\n2\n3", 2, false) == std::vector<std::string>({"2", "3"}));
    VF_CHECK(t,
             launcher::log_lines("\x1b", 2, false).size() == 1 && launcher::log_lines("", 2, true).empty());
}

VfResult call(VfEngine& e, const char* command, const std::string& params, std::string* error) {
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    error->clear();
    const VfResult r = execute_command(e, "user", command, yyjson_doc_get_root(doc), out, error);
    yyjson_doc_free(doc);
    return r;
}

void wait_end(LauncherRuntime& l, usize i) {
    for (int k = 0; k < 500 && l.runs[i].process; ++k) {
        platform::sleep_ns(10'000'000);
        l.poll();
    }
}

void run_tests(test::Runner& t, VfEngine& e) {
    t.begin("launcher: programs");
    std::string error;
    LauncherRuntime& l = e.launcher;
    VF_CHECK(t, call(e, "launcher.list", "{}", &error) != VF_OK);
    VF_CHECK(t, launcher_load(l, kFile, "build/test_tmp/launcher", &error));
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"hello"})", &error) == VF_OK);
    wait_end(l, 0);
    VF_CHECK(t, l.runs[0].state == State::Done);
    const auto lines = launcher_log(l, 0, 10);
    VF_CHECK(t, !lines.empty() && lines[0] == "hello world");
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"fails"})", &error) == VF_OK);
    wait_end(l, 1);
    VF_CHECK(t, l.runs[1].state == State::Failed && l.runs[1].exit_code == 3);
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"missing"})", &error) != VF_OK);
    VF_CHECK(t, l.runs[4].state == State::Failed && !launcher_log(l, 4, 5).empty());
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"format c:"})", &error) != VF_OK); // only what is listed

    VF_CHECK(t, call(e, "launcher.run", R"({"id":"long"})", &error) == VF_OK);
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"long"})", &error) != VF_OK);
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"other"})", &error) != VF_OK &&
                    error.find("long") != std::string::npos);
    platform::sleep_ns(200'000'000);
    VF_CHECK(t, call(e, "launcher.stop", R"({"id":"long"})", &error) == VF_OK);
    wait_end(l, 2);
    VF_CHECK(t, l.runs[2].state == State::Stopped && !l.runs[2].process);
    VF_CHECK(t, call(e, "launcher.stop", R"({"id":"long"})", &error) != VF_OK);
    VF_CHECK(t, call(e, "launcher.run", R"({"id":"other"})", &error) == VF_OK);
    wait_end(l, 3);
    VF_CHECK(t, launcher_load(l, kFile, "build/test_tmp/launcher", &error)); // the window begins anew
    for (LauncherRuntime::Run& r : l.runs) {
        r.state = State::Idle;
    }
}

} // namespace

void run_launcher_tests(vf::test::Runner& t) {
    file_tests(t);
    std::string error;
    (void)platform::dir_create_all("build/test_tmp/launcher");
    VF_CHECK(t, platform::file_write_atomic(kFile, kText, &error));
    auto e = std::make_unique<VfEngine>();
    register_launcher_commands(*e);
    run_tests(t, *e);
    t.begin("launcher: the window by hand");
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1280, 720};
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures; // nothing is rendered
    editor::LauncherTestAccess::run(t, *e);
    ImGui::DestroyContext();
}
