// The board of the content: edits inside the files of the game, commands, checks and the page (ADR-095).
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

const std::string kDir = "build/test_tmp/board/";
const std::string kRows = kDir + "quests/first.toml", kGroups = kDir + "chapters/main.toml",
                  kSetup = kDir + "unit.vfboard.toml", kWiki = kDir + "unit.vfwiki.toml",
                  kItems = kDir + "items.toml";

constexpr const char* kSetupText = R"(format = 1
title = "Q"
wiki = "unit.vfwiki.toml"
icons = "items"
[rows]
folder = "quests"
title = "name"
text = "about"
icon = "icon"
order = "order"
group = "chapter"
pos = "pos"
after = "after"
after_most = 2
any = "any"
optional = "optional"
draft = "draft"
[groups]
folder = "chapters"
title = "name"
order = "order"
[[field]]
id = "get"
kind = "link"
to = "items"
count = "n"
most = 2
task = true
[[field]]
id = "tag"
kind = "value"
to = "items/tags"
count = "tag_n"
[[field]]
id = "read"
kind = "flag"
task = true
[[field]]
id = "make"
kind = "link"
to = "items"
task = true
among = "items/makes"
)";

constexpr const char* kRowsText = "# Стоит сверху\n"
                                  "[a]\n"
                                  "name = \"Ёж \\\"и\\\" ко\" # about the name\n"
                                  "chapter = \"one\"\n"
                                  "pos = [0.0, 0.0]\n"
                                  "strange = { x = 1 }\n"
                                  "get = [\n  \"log\", # logs\n  \"stick\",\n]\n"
                                  "n = [4, 2]\n"
                                  "\n"
                                  "# B stands here\n"
                                  "[b]\n"
                                  "name = \"B\"\n"
                                  "chapter = \"one\"\n"
                                  "pos = [2.0, 0.0]\n"
                                  "after = [\"a\"]\n"
                                  "read = 1";

std::string file(const std::string& path) {
    std::string text, ignored;
    (void)platform::file_read_all(path, &text, 1 << 20, &ignored);
    return text;
}

VfResult call(VfEngine& e, const char* name, const std::string& params, std::string* error,
              std::string* result = nullptr, const char* source = "user") {
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    error->clear();
    const VfResult r = execute_command(e, source, name, yyjson_doc_get_root(doc), out, error);
    yyjson_doc_free(doc);
    if (result) {
        *result = out.str();
    }
    return r;
}

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

void text_tests(test::Runner& t) {
    for (const bool crlf : {false, true}) {
        t.begin("board: edits keep the rest of the file");
        std::string text;
        for (const char* c = kRowsText; *c; ++c) {
            text += crlf && *c == '\n' ? "\r\n" : std::string(1, *c);
        }
        const std::string nl = crlf ? "\r\n" : "\n";
        board::Content c;
        std::string error;
        VF_CHECK(t, board::read_content({{"f.toml", false, text}}, &c, &error) && c.rows.size() == 2);
        const board::Row* a = c.find("a");
        VF_CHECK(t, a && a->line == 2 && a->get("name") == "Ёж \"и\" ко" && a->all("get").size() == 2 &&
                        a->number("n", 1) == 2 && c.find("b")->flag("read"));
        // The value alone changes; its comment, the odd key and the list over lines stay.
        VF_CHECK(t, board::edit(&c, false, "a", {{"name", board::literal("Я\n\"")}}, {}, &error));
        VF_CHECK(t, has(c.files[0].text, "name = \"Я\\n\\\"\" # about the name" + nl) &&
                        has(c.files[0].text, "strange = { x = 1 }" + nl) &&
                        c.find("a")->get("name") == "Я\n\"");
        VF_CHECK(t, board::edit(&c, false, "a", {{"get", "[\"coal\"]"}, {"n", std::nullopt}, {"order", "3"}},
                                {}, &error));
        VF_CHECK(t,
                 has(c.files[0].text, "get = [\"coal\"]" + nl + "order = 3" + nl + nl + "# B stands here") &&
                     !has(c.files[0].text, "n = ["));
        // At the end of a file without a last line break.
        VF_CHECK(t, board::edit(&c, false, "b", {{"order", "4"}}, {}, &error) &&
                        c.files[0].text.ends_with("read = 1" + nl + "order = 4" + nl));
        VF_CHECK(t, !board::edit(&c, false, "a", {{"strange", "1"}}, {}, &error) && has(error, "table"));
        VF_CHECK(t, board::edit(&c, false, "c", {{"name", "\"C\""}}, "f.toml", &error) &&
                        c.files[0].text.ends_with("order = 4" + nl + nl + "[c]" + nl + "name = \"C\"" + nl));
        VF_CHECK(t, !board::edit(&c, false, "Bad id", {}, "f.toml", &error));
        VF_CHECK(t, board::remove(&c, false, "b", &error) && c.rows.size() == 2 &&
                        has(c.files[0].text, "# B stands here" + nl + "[c]") &&
                        has(c.files[0].text, "# Стоит"));
        board::Setup s;
        VF_CHECK(t, board::parse_board(kSetupText, "s", &s, &error));
        VF_CHECK(t, board::edit(&c, false, "c", {{"after", "[\"a\"]"}}, {}, &error) &&
                        board::rename(s, &c, false, "a", "first", &error) && !c.find("a") &&
                        c.find("c")->get("after") == "first");
        VF_CHECK(t, !board::rename(s, &c, false, "c", "first", &error) && has(error, "already"));
    }
    t.begin("board: setup");
    board::Setup s;
    std::string error;
    const char* bad[][2] = {
        {"title = \"x\"", "format"},
        {"format = 1", "[rows]"},
        {"format = 1\n[rows]\nfolder=\"q\"\ntitle=\"n\"", "are needed"},
        {"format = 1\ncolour = 1", "unknown key"},
    };
    for (const auto& b : bad) {
        VF_CHECK(t, !board::parse_board(b[0], "s", &s, &error) && has(error, b[1]));
    }
    VF_CHECK(t, !board::parse_board(std::string(kSetupText) + "[[field]]\nid=\"z\"\nkind=\"link\"", "s", &s,
                                    &error) &&
                    has(error, "'to'"));
}

void command_tests(test::Runner& t, VfEngine& e) {
    t.begin("board: commands");
    std::string error, out;
    for (const char* dir : {"", "quests", "chapters"}) {
        (void)platform::dir_create_all(kDir + dir);
    }
    for (const std::string& f : {kDir + "quests/two.toml", kDir + "quests/one.toml"}) {
        (void)platform::file_delete(f);
    }
    const std::pair<std::string, const char*> files[] = {
        {kSetup, kSetupText},
        {kRows, kRowsText},
        {kGroups, "[one]\nname = \"One\"\norder = 1\n"},
        {kItems, "[log]\nname = \"Log\"\ntags = [\"wood\"]\nmakes = \"stick\"\n[stick]\nname = \"Stick\"\n"},
        {kWiki, "format = 1\ntitle = \"W\"\n[[section]]\nid = \"items\"\ntitle = \"Items\"\nsource = "
                "[\"items.toml\"]\n"
                "fields = [{ id = \"tags\", title = \"Tags\", names = { wood = \"Wood\" } }, { id = "
                "\"makes\", title = \"Makes\" }]\n"
                "[[entry]]\nsection = \"items\"\nid = \"sword\"\ntitle = \"Sword\"\nstatus = \"planned\"\n"}};
    for (const auto& [path, text] : files) {
        VF_CHECK(t, platform::file_write_atomic(path, text, &error));
    }
    VF_CHECK(t, call(e, "board.info", "{}", &error) != VF_OK && has(error, "board.open"));
    VF_CHECK(t, call(e, "board.open", "{\"path\":\"" + kSetup + "\"}", &error, &out) == VF_OK && e.wiki.open);
    VF_CHECK(t, has(out, "\"rows\":2") && has(out, "\"problems\":0"));

    // A whole chapter of an agent: one step, drafts, places by themselves, any order.
    const char* chapter = R"({"groups":[{"id":"two","title":"Two"}],"rows":[
        {"id":"y","title":"Y","group":"two","after":["x"],"fields":{"tag":{"wood":3},"read":true}},
        {"id":"x","title":"X","group":"two","after":["b"],"fields":{"get":{"log":4,"stick":1}}},
        {"id":"z","title":"Z","group":"two","after":["x"],"fields":{"make":"stick"}}]})";
    VF_CHECK(t, call(e, "board.set", chapter, &error, &out, "ai:test") == VF_OK && has(out, "\"drafts\":3") &&
                    has(out, R"("created":["two","y","x","z"])") && has(out, "\"problems\":0"));
    const std::string two = file(kDir + "quests/two.toml");
    VF_CHECK(t, has(two, "get = [\"log\", \"stick\"]\nn = [4, 1]\n") &&
                    has(two, "tag = \"wood\"\ntag_n = 3\n") && has(two, "draft = 1") && has(two, "read = 1"));
    VF_CHECK(t, has(file(kGroups), "[two]\nname = \"Two\"\norder = 2\n") && file(kRows) == kRowsText);
    const board::Row *y = e.board.content.find("y"), *z = e.board.content.find("z");
    VF_CHECK(t,
             y && z && (y->number("pos") != z->number("pos") || y->number("pos", 1) != z->number("pos", 1)));
    VF_CHECK(t, call(e, "board.get", R"({"rows":["x"]})", &error, &out) == VF_OK &&
                    has(out, R"("fields":{"get":{"log":4,"stick":1}},"opens":["y","z"])"));
    // Only a person takes them into the game.
    VF_CHECK(t, call(e, "board.accept", R"({"group":"two"})", &error, nullptr, "ai:test") != VF_OK);
    VF_CHECK(t, call(e, "board.set", R"({"rows":[{"id":"x","draft":false}]})", &error, nullptr, "ai:test") !=
                    VF_OK);
    VF_CHECK(t, call(e, "board.accept", R"({"group":"two"})", &error, &out) == VF_OK &&
                    has(out, "\"drafts\":0") && !has(file(kDir + "quests/two.toml"), "draft"));
    VF_CHECK(t, call(e, "board.undo", "{}", &error) == VF_OK && e.board.content.find("x")->flag("draft"));
    VF_CHECK(t, call(e, "board.undo", "{}", &error) == VF_OK && !e.board.content.find("x") &&
                    !platform::file_exists(kDir + "quests/two.toml") &&
                    file(kGroups) == "[one]\nname = \"One\"\norder = 1\n");
    VF_CHECK(t, call(e, "board.redo", "{}", &error) == VF_OK && file(kDir + "quests/two.toml") == two);
    VF_CHECK(t, call(e, "board.remove", R"({"groups":["two"]})", &error) == VF_OK &&
                    e.board.content.rows.size() == 2);

    t.begin("board: a mistake changes nothing");
    const char* bad[][2] = {
        {R"({"rows":[{"id":"q","title":"Q"}]})", "needs a title and a group"},
        {R"({"rows":[{"id":"q","title":"Q","group":"none"}]})", "no group"},
        {R"({"rows":[{"id":"a","title":"New"},{"id":"a","after":["none"]}]})", "does not exist"},
        {R"({"rows":[{"id":"a","fields":{"get":["log","stick","log"]}}]})", "at most 2"},
        {R"({"rows":[{"id":"a","fields":{"get":{"log":0}}}]})", "count"},
        {R"({"rows":[{"id":"a","fields":{"gets":"log"}}]})", "no field"},
        {R"({"rows":[{"id":"a","hidden":true}]})", "no 'hidden'"},
        {R"({"rows":[{"id":"a","pos":[1]}]})", "'pos'"},
        {R"({"rows":[{"id":"a","colour":1}]})", "colour"},
    };
    const std::string before = file(kRows);
    for (const auto& b : bad) {
        VF_CHECK(t, call(e, "board.set", b[0], &error) != VF_OK && has(error, b[1]));
    }
    VF_CHECK(t, file(kRows) == before);

    t.begin("board: check");
    const std::pair<const char*, const char*> wrong[] = {
        {R"({"rows":[{"id":"a","after":["b"]}]})", "circle"},
        {R"({"rows":[{"id":"a","fields":{"get":"sword"}}]})", "not in the game yet"},
        {R"({"rows":[{"id":"a","fields":{"get":"nothing"}}]})", "there is no 'nothing'"},
        {R"({"rows":[{"id":"a","fields":{"get":null}}]})", "no tasks"},
        {R"({"rows":[{"id":"a","fields":{"tag":"stone"}}]})", "nothing is 'stone'"},
        {R"({"rows":[{"id":"a","fields":{"make":"log"}}]})", "nobody can make 'log'"},
        {R"({"rows":[{"id":"a","optional":true}]})", "which is optional"},
        {R"({"rows":[{"id":"a","draft":true}]})", "which is a draft"},
        {R"({"rows":[{"id":"a","title":""}]})", "no title"},
        {R"({"rows":[{"id":"a","pos":[2,0]}]})", "lies on"},
    };
    for (const auto& [params, what] : wrong) {
        VF_CHECK(t, call(e, "board.set", params, &error) == VF_OK &&
                        call(e, "board.check", "{}", &error, &out) == VF_OK && has(out, what));
        VF_CHECK(t, call(e, "board.undo", "{}", &error) == VF_OK && e.board.problems.empty());
    }

    t.begin("board: somebody else writes the files");
    const auto write_later = [&](const std::string& path, const std::string& text) {
        u64 was = 0, now = 0;
        (void)platform::file_write_time(path, &was);
        for (u32 i = 0; i < 100 && now <= was; ++i) { // the clock of the disk is coarse
            platform::sleep_ns(5'000'000);
            VF_CHECK(t, platform::file_write_atomic(path, text, &error));
            (void)platform::file_write_time(path, &now);
        }
    };
    write_later(kRows, std::string(kRowsText) +
                           "\n[other]\nname = \"O\"\nchapter = \"one\"\nread = 1\npos = [5, 5]\n");
    VF_CHECK(t, call(e, "board.info", "{}", &error, &out) == VF_OK && has(out, "\"rows\":3"));
    write_later(kRows, "[a");
    VF_CHECK(t, call(e, "board.set", R"({"rows":[{"id":"a","title":"N"}]})", &error) != VF_OK &&
                    has(error, "first.toml") && file(kRows) == "[a" && e.board.content.rows.size() == 3);
    write_later(kRows, kRowsText);
    VF_CHECK(t, call(e, "board.info", "{}", &error, &out) == VF_OK && has(out, "\"rows\":2"));
}

} // namespace

namespace vf::editor {
struct BoardTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;
    ImVec2 mouse{};

    void frame(bool down) {
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60;
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        ed.board_page(e);
        ImGui::EndFrame();
    }
    ImVec2 at(f32 x, f32 y) const {
        const BoardUi& u = ed.m_board;
        return {u.mid_x + (x - u.x) * u.zoom * 64, u.mid_y + (y - u.y) * u.zoom * 64};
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
        for (u32 i = 0; i < 41; ++i) { // the next press is no double click
            frame(false);
        }
    }
    void run() {
        t.begin("board: page by mouse");
        std::string error;
        VF_CHECK(t, call(e, "board.show", R"({"row":"a"})", &error) == VF_OK && e.board.shown);
        for (u32 i = 0; i < 5; ++i) {
            frame(false);
        }
        BoardUi& u = ed.m_board;
        const board::Content& c = e.board.content;
        VF_CHECK(t, u.selected == "a" && u.group == "one");
        drag(at(0.5f, 0.5f), at(0.5f, 1.5f));
        VF_CHECK(t, c.find("a")->number("pos", 1) == 1 && has(file(kRows), "pos = [0.0, 1.0]"));
        drag(at(1, 1.5f), at(2.5f, 0.5f)); // from the dot of A to B: the arrow goes and comes back
        VF_CHECK(t, c.find("b")->all("after").empty());
        drag(at(1, 1.5f), at(2.5f, 0.5f));
        VF_CHECK(t, c.find("b")->get("after") == "a");
        drag(at(1, 1.5f), at(2.5f, 2.5f)); // to an empty place: a new card
        VF_CHECK(t, c.rows.size() == 3 && c.rows[2].id == "one_1" && c.rows[2].get("after") == "a" &&
                        c.rows[2].number("pos", 1) == 2 && u.selected == "one_1");
        ImGui::GetIO().AddInputCharactersUTF8("Дом");
        frame(false);
        frame(false);
        drag(at(2.5f, 0.5f), at(2.5f, 0.5f));
        VF_CHECK(t, has(c.find("one_1")->get("name"), "Дом") && u.selected == "b");
        ed.board_action(e, Action::BoardDelete);
        VF_CHECK(t, !c.find("b"));
        frame(false);
        ed.undo(e, false);
        VF_CHECK(t, c.find("b") != nullptr);
        ed.board_add_group(e);
        frame(false);
        frame(false);
        VF_CHECK(t, c.groups.size() == 2 && u.group == "group_1" && u.selected.empty());
        u.problems = true;
        u.filter = "дом";
        frame(false);
        VF_CHECK(t, Editor::page_action_available(e, Action::Undo) &&
                        Editor::page_action_available(e, Action::BoardFit) &&
                        !Editor::page_action_available(e, Action::PlanAdd) &&
                        !Editor::page_action_available(e, Action::FileClose));
        VF_CHECK(t, call(e, "wiki.show", "{}", &error) == VF_OK && !e.board.shown);
    }
};
} // namespace vf::editor

void run_board_tests(vf::test::Runner& t) {
    text_tests(t);
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = {1280, 720};
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    {
        auto e = std::make_unique<VfEngine>();
        register_plan_commands(*e);
        register_wiki_commands(*e);
        register_board_commands(*e);
        command_tests(t, *e);
        auto access = std::make_unique<editor::BoardTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
}
