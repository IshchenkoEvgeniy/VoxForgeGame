// The encyclopedia: file, content of the game, links, commands and the page of the editor (ADR-090).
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

constexpr const char* kFile = "build/test_tmp/wiki/unit.vfwiki.toml";
constexpr const char* kItems = "build/test_tmp/wiki/items_a.toml";
constexpr const char* kPlan = "build/test_tmp/wiki/unit.vfplan.toml";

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

bool has(const std::string& s, std::string_view part) {
    return s.find(part) != std::string::npos;
}

// A new time on the file, whatever the resolution of the clock of the disk.
void write_new(test::Runner& t, const char* file, const std::string& text) {
    std::string error;
    u64 before = 0, now = 0;
    (void)platform::file_write_time(file, &before);
    now = before;
    for (u32 i = 0; i < 50 && now == before; ++i) {
        platform::sleep_ns(5'000'000);
        VF_CHECK(t, platform::file_write_atomic(file, text, &error) && platform::file_write_time(file, &now));
    }
}

void file_tests(test::Runner& t) {
    t.begin("wiki: file");
    std::string text, error;
    wiki::Wiki w, back;
    VF_CHECK(t, platform::file_read_all("examples/wiki/forest.vfwiki.toml", &text, 1 << 20, &error) &&
                    wiki::parse_wiki(text, "w", &w, &error));
    VF_CHECK(t, wiki::wiki_to_toml(w) == text); // nobody's comments but the first line are kept
    w.entries[0].fields["odd"] = {"x"};
    VF_CHECK(t, !wiki::validate(w, &error) && has(error, "no field 'odd'"));
    w.entries[0].fields.erase("odd");
    w.entries[0].text = "a \"quoted\" \\ line\nand Ёж";
    w.entries[0].fields["drops"] = {"fang", "stick"};
    w.entries[0].links = {"items/torch"};
    w.sections[0].fields[1].optional = true;
    w.sections[0].fields[0].id = "health.max";
    w.entries[0].fields.erase("health");
    w.entries[0].fields["health.max"] = {"1.5"};
    VF_CHECK(t, wiki::parse_wiki(wiki::wiki_to_toml(w), "w", &back, &error) && back == w);
    const std::string s = "[[section]]\nid=\"a\"\ntitle=\"A\"\n";
    const char* bad[][2] = {
        {"[[entry]]\nsection=\"b\"\nid=\"x\"\ntitle=\"x\"", "no section 'b'"},
        {"[[entry]]\nsection=\"a\"\nid=\"x\"", "needs a title"},
        {"[[entry]]\nsection=\"a\"\nid=\"x y\"\ntitle=\"x\"", "an id is"},
        {"[[entry]]\nsection=\"a\"\nid=\"x\"\ntitle=\"x\"\nstatus=\"done\"", "'status' is"},
        {"[[entry]]\nsection=\"a\"\nid=\"x\"\ntitle=\"x\"\nlinks=[\"y\"]", "section/id"},
        {"[[entry]]\nsection=\"a\"\nid=\"x\"\ntitle=\"x\"\ncolour=1", "unknown key"},
        {"[[section]]\nid=\"a\"\ntitle=\"A\"", "used once"},
        {"[[section]]\nid=\"b\"\ntitle=\"B\"\nfields=[{id=\"f\",title=\"F\",kind=\"link\"}]", "only a link"},
        {"[[section]]\nid=\"b\"\ntitle=\"B\"\nsource=[\"x*/a.toml\"]", "at most one '*'"},
        {"[[section]]\nid=\"b\"\ntitle=\"B\"\ninside=\"no\"", "inside"},
        {"[[entry]]\nsection=\"a\"\nid=\"x\"\ntitle=\"x\"\ngroup=\"no\"", "group"},
        {"[[entry]]\nsection=\"a\"\nid=\"x\"\ntitle=\"x\"\nparts=[\"a*b*\"]", "*"},
        {"[[entry]", "syntax"},
    };
    for (const auto& b : bad) {
        VF_CHECK(t, !wiki::parse_wiki(s + b[0], "p", &back, &error) && has(error, b[1]));
    }
    VF_CHECK(t, wiki::lower("ЁЖ Ночной ХОДОК Wolf") == "ёж ночной ходок wolf");
    VF_CHECK(t, wiki::value_id("adventure:grass[wet=true]") == "grass" && wiki::value_id("a") == "a");

    VF_CHECK(t, wiki::matches("*_ore", "iron_ore") && !wiki::matches("*_ore", "ore") &&
                    wiki::matches("oak_*", "oak_log") && !wiki::matches("oak_*", "big_oak") &&
                    wiki::matches("a*a", "aa") && !wiki::matches("a*a", "a") && wiki::matches("oak", "oak"));

    t.begin("wiki: content");
    wiki::Data d;
    const wiki::Section* items = w.find_section("items");
    wiki::Section biomes;
    biomes.id = "biomes";
    biomes.list = "hills.biomes";
    wiki::read_data(biomes, "[[hills.biomes]]\nname=\"bog\"\nsurface=[{state=\"g\"},{state=\"m\"}]", "b",
                    false, &d);
    wiki::read_data(biomes, "[x]\ny=1", "none", false, &d);
    wiki::read_data(*items, "[[broken", "c", false, &d);
    VF_CHECK(t, d.sections["biomes"].size() == 1 && d.sections["biomes"][0].id == "bog" &&
                    d.sections["biomes"][0].get("surface.state")->size() == 2);
    VF_CHECK(t, d.errors.size() == 2 && has(d.errors[0], "hills.biomes") && has(d.errors[1], "syntax"));
    wiki::read_data(*items, "[den_1]\na=1\n[den_2]\na=2\n[b2]\n", "f", false, &d);
    wiki::read_data(*items, "[den]\na=5\ntool=\"axe\"\n[ghost]\n", "g", true, &d);
    const std::vector<wiki::DataEntry>& list = d.sections["items"];
    VF_CHECK(t, list.size() == 2 && wiki::link_key(w, "items", "n:den_7[a=1]") == "items/den" &&
                    wiki::link_key(w, "monsters", "den_7") == "monsters/den_7");
    for (const wiki::DataEntry& x : list) {
        VF_CHECK(t, x.id == "b2" || (x.id == "den" && x.variants == 2 && x.get("a")->front() == "1" &&
                                     x.get("tool")->front() == "axe" && !x.get("none")));
    }
}

// A tree of many blocks is one entry; a biome names the tree, not its blocks.
void index_tests(test::Runner& t) {
    t.begin("wiki: groups and parts");
    std::string error;
    wiki::Wiki w;
    wiki::Data d;
    VF_CHECK(t, wiki::parse_wiki(R"(
[[section]]
id = "b"
title = "Blocks"
source = ["b.toml"]
groups = [{ id = "ores", title = "Ores", match = ["*_ore"] }, { id = "trees", title = "Trees" }]
[[section]]
id = "lands"
title = "Lands"
source = ["l.toml"]
fields = [{ id = "grows", title = "Grows", kind = "link", to = "b", key = "plants cover.state", back = "Grows in" }]
[[entry]]
section = "b"
id = "oak"
title = "Oak"
group = "trees"
parts = ["oak_*", "big_oak"]
)",
                                 "w", &w, &error));
    wiki::read_data(w.sections[0], "[oak_log]\n[oak_leaves]\n[iron_ore]\n[sand]\n", "b", false, &d);
    wiki::read_data(w.sections[1],
                    "[wood]\nplants=[\"g:big_oak\"]\ncover=[{state=\"g:sand\"},{state=\"g:none\"}]\n", "l",
                    false, &d);
    const wiki::Index x = wiki::build_index(w, d);
    const wiki::Row *oak = x.find("b/oak"), *log = x.find("b/oak_log"), *land = x.find("lands/wood");
    VF_CHECK(t, oak && log && land && x.find("b/iron_ore") && x.find("b/sand"));
    if (!oak || !log || !land) {
        return;
    }
    VF_CHECK(t, oak->parts.size() == 2 && &x.whole(*log) == oak && &x.whole(*oak) == oak);
    VF_CHECK(t, oak->status == wiki::Status::InGame && oak->group == 1 && log->group == 1);
    VF_CHECK(t, x.find("b/iron_ore")->group == 0 && x.find("b/sand")->group == -1);
    const wiki::Field& grows = w.sections[1].fields[0];
    VF_CHECK(t, land->values(grows).size() == 3 && x.follow(w, grows, "g:big_oak") == oak &&
                    x.follow(w, grows, "g:sand") == x.find("b/sand") && !x.follow(w, grows, "g:none"));
    VF_CHECK(t, x.broken.size() == 1 && has(x.broken[0].text, "none"));
}

void command_tests(test::Runner& t, VfEngine& e) {
    t.begin("wiki: commands");
    std::string error, out;
    (void)platform::dir_create_all("build/test_tmp/wiki");
    (void)platform::file_delete(kFile);
    VF_CHECK(t,
             platform::file_write_atomic(kPlan, "[[card]]\nid=\"c1\"\ntitle=\"Card\"\npos=[0,0]\n", &error));
    write_new(t, kItems, "[coal]\nname=\"Coal\"\nburns=80\nabout=\"Black\"\n");
    VF_CHECK(t, call(e, "wiki.info", "{}", &error) != VF_OK && has(error, "no encyclopedia is open"));
    VF_CHECK(t,
             call(e, "wiki.new",
                  std::string("{\"path\":\"") + kFile + "\",\"title\":\"T\",\"plan\":\"unit.vfplan.toml\"}",
                  &error) == VF_OK);
    VF_CHECK(
        t,
        call(
            e, "wiki.set",
            R"({"sections":[{"id":"m","title":"Monsters","fields":[{"id":"hp","title":"HP","kind":"number"},{"id":"drops","title":"Drops","kind":"link","to":"items"}]},{"id":"items","title":"Items","source":["items_*.toml"],"fields":[{"id":"burns"},{"id":"use"}]}],
            "entries":[{"entry":"m","title":"Волк","fields":{"hp":12,"drops":["coal","bone"]},"cards":["c1"]}]})",
            &error, &out) == VF_OK &&
            has(out, "m/entry-1") && has(out, "items/bone"));
    const wiki::Index& x = e.wiki.index;
    VF_CHECK(t, x.rows.size() == 2 && x.find("items/coal") && x.find("items/coal")->title == "Coal" &&
                    x.find("items/coal")->status == wiki::Status::InGame);
    VF_CHECK(t, call(e, "wiki.get", R"({"entries":["items/coal"]})", &error, &out) == VF_OK &&
                    has(out, "Black") && has(out, "m/entry-1") && has(out, "items_a.toml:1"));
    VF_CHECK(t, call(e, "wiki.get", R"({"entries":["m/entry-1"]})", &error, &out) == VF_OK &&
                    has(out, "\"Card\""));
    VF_CHECK(t, call(e, "wiki.find", R"({"text":"вол"})", &error, &out) == VF_OK && has(out, "\"found\":1"));
    VF_CHECK(t, call(e, "wiki.check", "{}", &error, &out) == VF_OK && has(out, "items/bone") &&
                    has(out, "has no text"));

    // What the content says is changed in the content; the rest can be added here.
    VF_CHECK(t, call(e, "wiki.set", R"({"entries":[{"entry":"items/coal","fields":{"burns":5}}]})", &error) !=
                        VF_OK &&
                    has(error, "items_a.toml:1"));
    VF_CHECK(t,
             call(e, "wiki.set", R"({"entries":[{"entry":"items/coal","status":"idea"}]})", &error) != VF_OK);
    VF_CHECK(t, call(e, "wiki.set", R"({"entries":[{"entry":"items/coal","fields":{"use":"fire"}}]})",
                     &error) == VF_OK &&
                    e.wiki.wiki.entries.size() == 2);
    VF_CHECK(t, call(e, "wiki.set", R"({"entries":[{"entry":"items/coal","fields":{"use":null}}]})",
                     &error) == VF_OK &&
                    e.wiki.wiki.entries.size() == 1);

    // One mistake: nothing changes.
    VF_CHECK(
        t,
        call(
            e, "wiki.set",
            R"({"entries":[{"entry":"m/entry-1","title":"Z"},{"entry":"m/entry-1","fields":{"hp":"many"}}]})",
            &error) != VF_OK &&
            x.find("m/entry-1")->title == "Волк");
    // An idea gets the id of the content: it is in the game by itself.
    VF_CHECK(t, call(e, "wiki.set", R"({"entries":[{"entry":"items/b","title":"Bone","text":"White"}]})",
                     &error) == VF_OK);
    VF_CHECK(t, call(e, "wiki.set", R"({"entries":[{"entry":"m/entry-1","add_links":["items/b"]}]})",
                     &error) == VF_OK);
    VF_CHECK(t,
             call(e, "wiki.set", R"({"entries":[{"entry":"items/b","rename":"bone"}]})", &error) == VF_OK &&
                 e.wiki.wiki.find("m", "entry-1")->links[0] == "items/bone" && x.broken.empty());
    write_new(t, kItems, "[coal]\nname=\"Coal\"\n[bone]\nname=\"Old bone\"\n");
    VF_CHECK(t, call(e, "wiki.get", R"({"entries":["items/bone"]})", &error, &out) == VF_OK &&
                    has(out, "in_game") && has(out, "White"));
    VF_CHECK(t, call(e, "wiki.remove", R"({"entries":["items/bone"]})", &error) == VF_OK &&
                    x.find("items/bone")->title == "Old bone"); // only the note goes
    VF_CHECK(t, call(e, "wiki.remove", R"({"entries":["items/bone"]})", &error) != VF_OK);
    VF_CHECK(t, call(e, "wiki.undo", "{}", &error) == VF_OK && x.find("items/bone")->title == "Bone");
    VF_CHECK(t, call(e, "wiki.redo", "{}", &error) == VF_OK && x.find("items/bone")->title == "Old bone");
    VF_CHECK(t, call(e, "wiki.remove", R"({"sections":["items"]})", &error) != VF_OK); // a field goes there
    VF_CHECK(t, call(e, "wiki.remove", R"({"entries":["m/entry-1"]})", &error) == VF_OK &&
                    call(e, "wiki.undo", "{}", &error) == VF_OK && x.find("m/entry-1"));

    VF_CHECK(t, call(e, "wiki.set",
                     R"({"sections":[{"id":"items","groups":[{"id":"g","title":"G","match":["co*"]}]}]})",
                     &error) == VF_OK);
    VF_CHECK(t, call(e, "wiki.find", R"({"section":"items","group":"g"})", &error, &out) == VF_OK &&
                    has(out, "\"found\":1") && has(out, "items/coal"));
    VF_CHECK(t, call(e, "wiki.set", R"({"entries":[{"entry":"items/bone","group":"no"}]})", &error) != VF_OK);
    VF_CHECK(t, call(e, "wiki.undo", "{}", &error) == VF_OK && x.find("items/coal")->group == -1);

    // Another program writes the file.
    std::string text;
    VF_CHECK(t, platform::file_read_all(kFile, &text, 1 << 20, &error));
    write_new(t, kFile, "[[entry]");
    VF_CHECK(t, call(e, "wiki.set", R"({"title":"lost"})", &error) != VF_OK && has(error, "broken"));
    write_new(t, kFile, text);
    VF_CHECK(t, call(e, "wiki.set", R"({"title":"kept"})", &error) == VF_OK && e.wiki.wiki.title == "kept");
}

} // namespace

namespace vf::editor {
struct WikiTestAccess {
    test::Runner& t;
    VfEngine& e;
    Editor ed;

    void frame() {
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        ed.wiki_page(e);
        ImGui::EndFrame();
    }
    static usize count(const WikiUi& u) {
        usize n = 0;
        for (const WikiUi::Block& b : u.shown) {
            n += b.rows.size();
        }
        return n;
    }
    void run() {
        t.begin("wiki: page");
        std::string error;
        VF_CHECK(t, call(e, "wiki.show", R"({"entry":"m/entry-1"})", &error) == VF_OK && e.wiki.shown);
        for (u32 i = 0; i < 3; ++i) {
            frame();
        }
        WikiUi& u = ed.m_wiki;
        VF_CHECK(t, u.at.entry == "m/entry-1" && u.at.section == "m" && count(u) == 1);
        ed.wiki_action(e, Action::WikiAdd);
        for (u32 i = 0; i < 5; ++i) {
            frame();
        }
        VF_CHECK(t, u.at.entry == "m/entry-2" && u.edit && count(u) == 2);
        // The new title has the keyboard: type over it, then leave.
        ImGui::GetIO().AddInputCharactersUTF8("Лис");
        frame();
        frame();
        for (const bool down : {true, false}) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, down);
            frame();
        }
        frame();
        VF_CHECK(t, e.wiki.index.find("m/entry-2")->title == "Лис");
        ed.wiki_action(e, Action::WikiDelete);
        frame();
        frame();
        VF_CHECK(t, !e.wiki.index.find("m/entry-2") && count(u) == 1);
        ed.undo(e, false);
        VF_CHECK(t, e.wiki.index.find("m/entry-2") != nullptr);
        u.filter = "COAL"; // in all sections
        frame();
        VF_CHECK(t, count(u) == 1 && e.wiki.index.rows[u.shown[0].rows[0]].key() == "items/coal");
        u.problems = true;
        frame();
        u.problems = false;
        VF_CHECK(t, call(e, "wiki.show", R"({"entry":"items"})", &error) == VF_OK);
        frame();
        frame();
        VF_CHECK(t, u.at.entry.empty() && u.at.section == "items");
        ed.wiki_action(e, Action::WikiBack);
        frame();
        VF_CHECK(t, u.at.section == "m");
        ed.wiki_action(e, Action::WikiForward);
        frame();
        VF_CHECK(t, u.at.section == "items" && u.forward.empty());
        u.at = {}; // the main page, then the section and an entry as forms
        frame();
        for (const bool form : {false, true}) {
            u.at = {"items", {}, form ? "items/coal" : ""};
            u.setup = u.edit = true;
            frame();
            u.tiles = !u.tiles;
            frame();
        }
        VF_CHECK(t, call(e, "wiki.show", R"({"entry":"items","edit":true})", &error) == VF_OK);
        frame();
        frame();
        VF_CHECK(t, u.at.section == "items" && u.setup && !u.edit);
        VF_CHECK(t, call(e, "wiki.show", R"({"text":"COAL"})", &error) == VF_OK);
        frame();
        frame();
        VF_CHECK(t, u.filter == "COAL" && count(u) == 1);
        u.filter.clear();

        // A recipe with its grid inside what it makes, and only there: not in the whole of its parts.
        (void)platform::file_write_atomic("build/test_tmp/wiki/recipes.toml",
                                          "[r]\nmakes=\"coal\"\nneeds=[\"bone\"]\nshape=[\"#1\",\".9\"]\n",
                                          &error);
        VF_CHECK(
            t, call(e, "wiki.set",
                    R"({"sections":[{"id":"r","title":"Recipe","source":["recipes.toml"],"title_from":"makes",
                         "inside":"makes","fields":[{"id":"makes","title":"Makes","kind":"link","to":"items"},
                         {"id":"needs","title":"Needs","kind":"link","to":"items"},
                         {"id":"shape","title":"Shape","kind":"grid"}]}]})",
                    &error) == VF_OK);
        VF_CHECK(t, call(e, "wiki.show", R"({"entry":"items/coal"})", &error) == VF_OK);
        frame();
        frame();
        VF_CHECK(t, u.at.entry == "items/coal");
        VF_CHECK(t, call(e, "wiki.undo", "{}", &error) == VF_OK);

        // Choosing by a field.
        write_new(t, kItems, "[coal]\nname=\"Coal\"\ntool=\"axe\"\n[sand]\nname=\"Sand\"\ntool=\"spade\"\n");
        VF_CHECK(t, call(e, "wiki.set",
                         R"({"sections":[{"id":"items","fields":[{"id":"burns"},{"id":"use"},
                         {"id":"tool","title":"Tool","filter":true,"names":{"axe":"Axe"}}]}]})",
                         &error) == VF_OK);
        VF_CHECK(t, call(e, "wiki.show", R"({"entry":"items"})", &error) == VF_OK);
        frame();
        frame();
        VF_CHECK(t, count(u) >= 2 && u.choices.size() == 1 && u.choices[0].options.size() == 2 &&
                        u.choices[0].options[0].title == "Axe");
        if (!u.choices.empty()) {
            u.choices[0].value = "axe";
            frame();
            VF_CHECK(t, count(u) == 1 && e.wiki.index.rows[u.shown[0].rows[0]].key() == "items/coal");
        }
        VF_CHECK(t, Editor::page_action_available(e, Action::WikiFind) &&
                        !Editor::page_action_available(e, Action::PlanAdd) &&
                        !Editor::page_action_available(e, Action::FileClose));
        VF_CHECK(t, call(e, "plan.show", "{}", &error) == VF_OK && !e.wiki.shown);
    }
};
} // namespace vf::editor

void run_wiki_tests(vf::test::Runner& t) {
    file_tests(t);
    index_tests(t);
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DisplaySize = {1280, 720};
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    {
        auto e = std::make_unique<VfEngine>();
        register_plan_commands(*e);
        register_wiki_commands(*e);
        command_tests(t, *e);
        auto access = std::make_unique<editor::WikiTestAccess>(t, *e);
        access->run();
    }
    ImGui::DestroyContext();
    for (const char* f : {kFile, kItems, kPlan}) {
        (void)platform::file_delete(f);
    }
}
