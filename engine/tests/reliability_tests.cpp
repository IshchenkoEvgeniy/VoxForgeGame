// What keeps a failure small: careful graphics after a hang, journals that a replay can read.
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

} // namespace

void run_reliability_tests(test::Runner& t) {
    safe_graphics_decision(t);
    journals(t);
}
