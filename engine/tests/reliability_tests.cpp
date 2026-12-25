// What keeps a failure small: careful graphics after a hang, journals that a replay can read.
#include "app/packaged.h"
#include "app/replay.h"
#include "app/safe_graphics.h"
#include "platform/platform.h"
#include "test.h"

using namespace vf;

namespace {

void safe_graphics_decision(test::Runner& t) {
    t.begin("safe graphics");
    GraphicsRecord r{"driver 1", false, false, false, 1000};
    VF_CHECK(t, safe_reason({}, "driver 1", 1000) == SafeReason::None); // the first start
    VF_CHECK(t, safe_reason(r, "driver 1", 9000) == SafeReason::None);  // closed in order
    r.open = true;
    VF_CHECK(t, safe_reason(r, "driver 1", 1030) == SafeReason::None); // another window, or it was killed
    VF_CHECK(t, safe_reason(r, "driver 1", 9000) == SafeReason::Hung);
    VF_CHECK(t, safe_reason(r, "driver 2", 9000) == SafeReason::None);
    r = {"driver 1", false, true, false, 1000};
    VF_CHECK(t, safe_reason(r, "driver 1", 1000) == SafeReason::Lost);
    r = {"driver 1", false, false, true, 1000};
    VF_CHECK(t, safe_reason(r, "driver 1", 1000) == SafeReason::Kept);
    VF_CHECK(t, safe_reason(r, "driver 2", 1000) == SafeReason::None);

    PictureSettings p;
    p.far = 2000;
    p.scale = 0.5f;
    const PictureSettings s = safe_picture(p);
    VF_CHECK(t, s.shadows == 0 && s.leaves == 0.0f && s.far == 0.0f && s.scale == 0.5f);
}

void journals(test::Runner& t) {
    t.begin("command journal");
    const std::string path = platform::temp_dir() + "vf_engine_tests_journal.jsonl";
    const std::string head = "{\"format\":\"vfjournal\",\"version\":1,\"seed\":7,\"tick_rate\":30,\"game\":"
                             "\"\",\"content\":[\"a\"]}\n";
    std::string error;
    ReplayRuntime r;
    const auto read = [&](const std::string& text) {
        std::string ignored;
        return platform::file_write_atomic(path, text, &ignored) && read_journal(path, &r, &error);
    };
    VF_CHECK(
        t,
        read(
            head +
            "{\"seq\":1,\"run\":2,\"tick\":2,\"source\":\"rpc\",\"name\":\"a.b\",\"args\":{\"x\":1}}\n"
            "{\"seq\":2,\"run\":2,\"tick\":2,\"nested\":true,\"source\":\"rpc\",\"name\":\"c\",\"args\":{}}\n"
            "{\"seq\":3,\"run\":3,\"tick\":3,\"source\":\"game\",\"name\":\"d\",\"args\":{}}\n"
            "{\"run\":4,\"input\":[[\"g:jump\",1,0,0]]}\n"
            "{\"run\":9,\"end\":true}\n"));
    VF_CHECK(t, r.header.seed == 7 && r.header.tick_rate == 30 && r.header.content.size() == 1);
    VF_CHECK(t, r.complete && r.playing && r.end_run == 9 && r.entries.size() == 2);
    VF_CHECK(t, r.entries.size() == 2 && r.entries[0].args == "{\"x\":1}" &&
                    r.entries[1].kind == ReplayEntry::Kind::Input);
    // Died while it wrote a line: the rest is good.
    VF_CHECK(t, read(head + "{\"run\":5,\"crash\":true}\n{\"seq\":1,\"ru"));
    VF_CHECK(t, !r.complete && r.end_run == 5 && r.entries.empty() && r.notes.size() == 2);
    VF_CHECK(t, !read(head + "{\"seq\":1,\"ru\n{\"run\":5,\"end\":true}\n"));
    VF_CHECK(t, !read(""));
    VF_CHECK(t,
             !read("{\"seq\":1,\"tick\":0,\"source\":\"rpc\",\"name\":\"a\",\"args\":{}}\n")); // an old one
    platform::file_delete(path);
}

void start_file(test::Runner& t) {
    t.begin("start.toml of a game folder: without it nothing changes, a wrong one says why");
    const std::string dir = platform::temp_dir() + "vf_engine_tests_start", path = dir + "/start.toml";
    std::string error;
    std::vector<std::string> argv{"--headless"};
    Packaged p;
    platform::file_delete(path);
    VF_CHECK(t, read_start_file(dir, &argv, &p, &error) && !p.on && argv.size() == 1);
    const std::string here = platform::path_absolute(".");
    for (const char* text : {"title = ", "game = \"a.dll\"", "title = \"../a\"", "title = \"..\"",
                             "title = \"a\"\nargs = \"--x\"", "title = \"a\"\ncontent = [1]"}) {
        VF_CHECK(t, platform::file_write_atomic(path, text, &error));
        error.clear();
        VF_CHECK(t,
                 !read_start_file(dir, &argv, &p, &error) && error.find("start.toml") != std::string::npos);
        VF_CHECK(t, !p.on && argv.size() == 1 && platform::path_absolute(".") == here);
    }
    VF_CHECK(
        t, platform::file_write_atomic(path,
                                       "title = \"My Game\"\ngame = \"g.dll\"\n"
                                       "content = [\"content/a\", \"content/b\"]\nargs = [\"--seed\", \"3\"]",
                                       &error));
    VF_CHECK(t, read_start_file(dir, &argv, &p, &error) && p.on && p.title == "My Game");
    VF_CHECK(t, p.log_dir.ends_with("games/My Game/logs"));
    VF_CHECK(t, argv == (std::vector<std::string>{"--game", "g.dll", "--content", "content/a", "--content",
                                                  "content/b", "--seed", "3", "--headless"}));
    VF_CHECK(t, platform::set_work_dir(here));
    platform::file_delete(path);
    platform::dir_remove_empty(dir);
}

} // namespace

void run_reliability_tests(test::Runner& t) {
    start_file(t);
    safe_graphics_decision(t);
    journals(t);
}
