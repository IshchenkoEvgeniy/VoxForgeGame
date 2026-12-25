// The stages of the game: what can be got when, commands and the page (ADR-096).
#include "app/engine.h"
#include "command/commands.h"
#include "editor/editor.h"
#include "platform/platform.h"
#include "test.h"

#include <imgui.h>
#include <memory>
#include <yyjson.h>

using namespace vf;

namespace {

const std::string kDir = "build/test_tmp/stages/";
const std::string kFile = kDir + "unit.vfstages.toml";

// Trees are taken by hand, stone with a pick, ore with a better one; the lamp is locked by a quest.
constexpr const char* kItems = R"([log]
name = "Log"
places = "log"
tags = ["wood"]
[bark]
name = "Bark"
tags = ["wood"]
[bench]
name = "Bench"
places = "bench_block"
[pick]
name = "Pick"
tool = "pick"
level = 1
[rock]
name = "Rock"
[pick2]
name = "Better pick"
tool = "pick"
level = 2
[ore]
name = "Ore"
[lamp]
name = "Lamp"
[egg]
name = "Egg"
[hen]
name = "Hen"
[fang]
name = "Fang"
)";
constexpr const char* kBlocks = R"([log]
[stone]
tool = "pick"
level = 1
drops = "rock"
[vein]
tool = "pick"
level = 2
drops = "ore"
[air]
drops = "lamp"
count = 0
)";
constexpr const char* kRecipes = R"([bench]
makes = "bench"
any = "wood"
[pick]
makes = "pick"
any = "wood"
at = "bench_block"
[pick2]
makes = "pick2"
needs = ["rock"]
at = "bench_block"
[lamp]
makes = "lamp"
needs = ["log"]
[egg]
makes = "egg"
needs = ["hen"]
[hen]
makes = "hen"
needs = ["egg"]
)";
constexpr const char* kWiki = R"(format = 1
title = "W"
[[section]]
id = "items"
title = "Items"
source = ["items.toml"]
[[section]]
id = "blocks"
title = "Blocks"
source = ["blocks.toml"]
[[section]]
id = "recipes"
title = "Recipes"
source = ["recipes.toml"]
[[section]]
id = "monsters"
title = "Monsters"
fields = [{ id = "drops", title = "Drops" }]
[[entry]]
section = "monsters"
id = "wolf"
title = "Wolf"
status = "planned"
fields = { drops = "fang" }
[[entry]]
section = "items"
id = "sword"
title = "Sword"
status = "planned"
)";
constexpr const char* kBoard = R"(format = 1
title = "Q"
wiki = "w.vfwiki.toml"
[rows]
folder = "quests"
title = "name"
group = "chapter"
pos = "pos"
after = "after"
any = "any"
draft = "draft"
[groups]
folder = "chapters"
title = "name"
[[field]]
id = "get"
kind = "link"
to = "items"
task = true
most = 4
[[field]]
id = "reward"
kind = "link"
to = "items"
[[field]]
id = "unlocks"
kind = "link"
to = "recipes"
)";
constexpr const char* kQuests = R"([light]
name = "Light"
chapter = "one"
pos = [0, 0]
get = ["rock"]
unlocks = "lamp"
[early]
name = "Early"
chapter = "one"
pos = [2, 0]
get = ["log"]
reward = "ore"
[lost]
name = "Lost"
chapter = "one"
pos = [4, 0]
get = ["egg"]
)";
constexpr const char* kStages = R"(format = 1
title = "S"
wiki = "w.vfwiki.toml"
board = "q.vfboard.toml"
[things]
section = "items"
tool = "tool"
level = "level"
tags = "tags"
places = "places"
[enemies]
section = "monsters"
[[way]]
section = "blocks"
gives = "drops"
amount = "count"
tool = "tool"
level = "level"
[[way]]
section = "recipes"
gives = "makes"
needs = "needs"
any = "any"
at = "at"
[[stage]]
id = "wood"
title = "Wood"
things = ["bench", "pick"]
[[stage]]
id = "stone"
title = "Stone"
goal = "Go"
start = ["pick"]
enemies = ["wolf"]
[[stage]]
id = "metal"
title = "Metal"
start = ["pick2"]
)";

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

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

void command_tests(test::Runner& t, VfEngine& e) {
    std::string error, out;
    t.begin("stages: file");
    stages::Stages s, back;
    VF_CHECK(t, stages::parse_stages(kStages, "s", &s, &error) && s.list.size() == 3 &&
                    s.setup.ways.size() == 2);
    const std::string text = stages::stages_to_toml(s);
    VF_CHECK(t, stages::parse_stages(text, "s", &back, &error) && back == s &&
                    stages::stages_to_toml(back) == text);
    const char* bad[][2] = {
        {"format = 1", "[things]"},
        {"format = 1\nwiki = \"w\"\n[things]\nsection = \"i\"\n[[stage]]\nid = \"a\"", "title"},
        {"format = 1\nwiki = \"w\"\n[things]\n[[stage]]\nid=\"a\"\ntitle=\"A\"\n[[stage]]\nid=\"a\""
         "\ntitle=\"A\"",
         "once"},
        {"format = 1\nwiki = \"w\"\n[things]\ncolour = 1", "unknown key"}};
    for (const auto& b : bad) {
        VF_CHECK(t, !stages::parse_stages(b[0], "s", &s, &error) && has(error, b[1]));
    }

    t.begin("stages: when a thing can be got");
    for (const char* dir : {"quests", "chapters"}) {
        (void)platform::dir_create_all(kDir + dir);
    }
    const std::pair<const char*, const char*> files[] = {
        {"items.toml", kItems},          {"blocks.toml", kBlocks},
        {"recipes.toml", kRecipes},      {"w.vfwiki.toml", kWiki},
        {"q.vfboard.toml", kBoard},      {"quests/one.toml", kQuests},
        {"unit.vfstages.toml", kStages}, {"chapters/main.toml", "[one]\nname = \"One\"\n"}};
    for (const auto& [name, body] : files) {
        VF_CHECK(t, platform::file_write_atomic(kDir + name, body, &error));
    }
    VF_CHECK(t, call(e, "stages.info", "{}", &error) != VF_OK && has(error, "stages.open"));
    VF_CHECK(t,
             call(e, "stages.open", "{\"path\":\"" + kFile + "\"}", &error, &out) == VF_OK && e.board.open);
    const auto stage = [&](const char* id) { return e.stages.result.things.find(id)->second.stage; };
    VF_CHECK(t, stage("log") == 0 && stage("bench") == 0 && stage("bark") == stages::kNever);
    // A pick can be made at once, but the second stage begins with it, and stone needs it.
    VF_CHECK(t, stage("pick") == 1 && e.stages.result.things.find("pick")->second.natural == 0);
    VF_CHECK(t, stage("rock") == 1 && stage("pick2") == 2 && stage("ore") == 2);
    // Locked by a quest that asks for stone; a block that gives nothing does not help.
    VF_CHECK(t, stage("lamp") == 1 && e.stages.result.quests.find("light")->second == 1);
    VF_CHECK(t, stage("egg") == stages::kNever && stage("hen") == stages::kNever); // each needs the other
    VF_CHECK(t, stage("fang") == 1);                                               // from the enemy
    VF_CHECK(t, call(e, "stages.why", R"({"thing":"ore"})", &error, &out) == VF_OK &&
                    has(out, R"({"thing":"ore","stage":"metal","how":"blocks/vein","needs":["pick2"]})") &&
                    has(out, R"("thing":"log")"));

    t.begin("stages: what is wrong");
    const auto finds = [&](const char* params, const char* what) {
        const bool ok = call(e, "stages.set", params, &error) == VF_OK &&
                        call(e, "stages.check", "{}", &error, &out) == VF_OK && has(out, what);
        return call(e, "stages.undo", "{}", &error) == VF_OK && ok;
    };
    VF_CHECK(t, call(e, "stages.check", "{}", &error, &out) == VF_OK && has(out, "\"mistakes\":2") &&
                    has(out, "the quest 'Early' gives too early: Ore") &&
                    has(out, "the quest 'Lost' cannot be done"));
    VF_CHECK(
        t,
        has(out,
            R"({"stage":"stone","kind":"hole","problem":"'Wolf' is not in the game yet","entry":"monsters/wolf"})"));
    VF_CHECK(t, has(out, R"("stage":"wood","kind":"hole","problem":"has no goal")"));
    VF_CHECK(t, finds(R"({"stages":[{"id":"metal","add_things":["rock"]}]})",
                      "'Rock' can be got too early: on the stage 'Stone'"));
    VF_CHECK(t, finds(R"({"stages":[{"id":"wood","add_things":["items/ore"]}]})",
                      "'Ore' can be got only later: on the stage 'Metal'"));
    VF_CHECK(t, finds(R"({"stages":[{"id":"wood","add_things":["egg"]}]})", "'Egg' cannot be got at all"));
    VF_CHECK(t,
             finds(R"({"stages":[{"id":"wood","add_things":["sword"]}]})", "'Sword' is not in the game yet"));
    VF_CHECK(t, finds(R"({"stages":[{"id":"wood","add_things":["none"]}]})", "there is no 'none'"));
    VF_CHECK(t, finds(R"({"stages":[{"id":"last","title":"Last"}]})", "nothing new can be got on it"));
    // A stage may begin with what is made on the one before it, not two before.
    VF_CHECK(t, finds(R"({"stages":[{"id":"metal","add_start":["bench"]}]})",
                      "'Bench' can be got too early: on the stage 'Wood'"));

    t.begin("stages: commands");
    VF_CHECK(t, call(e, "stages.set",
                     R"({"stages":[{"id":"metal","before":"wood"},{"id":"end","title":"End"}]})",
                     &error) == VF_OK);
    VF_CHECK(t, e.stages.stages.list[0].id == "metal" && e.stages.stages.list[3].id == "end");
    VF_CHECK(t, call(e, "stages.set", R"({"stages":[{"id":"metal","before":""}]})", &error) == VF_OK &&
                    e.stages.stages.list[3].id == "metal");
    VF_CHECK(t,
             call(e, "stages.set", R"({"stages":[{"id":"new"}]})", &error) != VF_OK && has(error, "title"));
    VF_CHECK(t, call(e, "stages.set", R"({"stages":[{"id":"end","before":"none"}]})", &error) != VF_OK);
    VF_CHECK(t, call(e, "stages.remove", R"({"stage":"end"})", &error) == VF_OK &&
                    e.stages.stages.list.size() == 3);
    VF_CHECK(t, call(e, "stages.redo", "{}", &error) != VF_OK);
    for (u32 i = 0; i < 3; ++i) {
        VF_CHECK(t, call(e, "stages.undo", "{}", &error) == VF_OK);
    }
    VF_CHECK(t, e.stages.stages.list[0].id == "wood" && e.stages.stages.list.size() == 3);
    // A quest changed on the board is seen at once.
    VF_CHECK(t,
             call(e, "board.set", R"({"rows":[{"id":"early","fields":{"reward":null}}]})", &error) == VF_OK &&
                 call(e, "stages.check", "{}", &error, &out) == VF_OK && !has(out, "Early"));
}

} // namespace

namespace vf::editor {
struct StagesTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;

    void frame(bool down = false) {
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60;
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        ed.stages_page(e);
        ImGui::EndFrame();
    }
    void run() {
        t.begin("stages: page");
        std::string error;
        VF_CHECK(t, call(e, "stages.show", R"({"stage":"stone"})", &error) == VF_OK && e.stages.shown);
        for (u32 i = 0; i < 4; ++i) {
            frame();
        }
        VF_CHECK(t, e.stages.focus.empty());
        ed.stages_add(e);
        VF_CHECK(t, e.stages.stages.list.size() == 4 && e.stages.stages.list[3].id == "stage_1");
        frame();
        ed.undo(e, false);
        VF_CHECK(t, e.stages.stages.list.size() == 3);
        ImGui::GetIO().AddMousePosEvent(60, 50); // the title of the first stage: type over it
        frame();
        frame();
        frame(true);
        frame();
        if (ImGui::GetIO().WantTextInput) {
            ImGui::GetIO().AddInputCharactersUTF8("Дерево");
            frame();
            frame();
            for (const bool down : {true, false}) {
                ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, down);
                frame();
            }
            VF_CHECK(t, has(e.stages.stages.list[0].title, "Дерево"));
        }
        VF_CHECK(t, Editor::page_action_available(e, Action::StagesAdd) &&
                        !Editor::page_action_available(e, Action::BoardAdd) &&
                        !Editor::page_action_available(e, Action::FileClose));
        VF_CHECK(t, call(e, "board.show", "{}", &error) == VF_OK && !e.stages.shown);
    }
};
} // namespace vf::editor

void run_stages_tests(vf::test::Runner& t) {
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = {1280, 720};
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    {
        auto e = std::make_unique<VfEngine>();
        register_wiki_commands(*e);
        register_board_commands(*e);
        register_stages_commands(*e);
        command_tests(t, *e);
        auto access = std::make_unique<editor::StagesTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
}
