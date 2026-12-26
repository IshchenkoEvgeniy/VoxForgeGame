// What a game brings in files: tables of its content (app/content_tables) and screens (ui/game_ui).
#include "app/engine.h"
#include "blocks/block_voxels.h"
#include "command/commands.h"
#include "core/strings.h"
#include "platform/platform.h"
#include "test.h"
#include "ui/game_ui.h"

#include <cstdio>
#include <memory>
#include <string>

namespace {

using namespace vf;
using vf::test::Runner;

const char* const kDir = "build/test_tmp/game_ui";

VfStr lit(const char* s) {
    return {s, static_cast<u32>(std::char_traits<char>::length(s))};
}
VfFieldDesc field(const char* name, u32 type, u32 offset, const char* registry = "", u32 count = 1) {
    return {lit(name), type, offset, count, 0, {}, lit(registry), {}, nullptr, nullptr};
}
VfTypeDesc type(const char* name, u32 size, const VfFieldDesc* fields, u32 count) {
    VfTypeDesc d{};
    d.struct_size = sizeof(VfTypeDesc);
    d.name = lit(name);
    d.version = 1;
    d.size = size;
    d.align = 4;
    d.fields = fields;
    d.field_count = count;
    return d;
}
void put(Runner& t, const std::string& path, std::string_view text) {
    std::string error;
    (void)platform::dir_create_all(
        (kDir + ("/" + path)).substr(0, std::string(kDir).size() + 1 + path.rfind('/')));
    VF_CHECK(t, platform::file_write_atomic(kDir + ("/" + path), text, &error));
}

struct Thing {
    VfStringId name, places, next;
    u32 stack;
};
const VfFieldDesc kThing[] = {
    field("name", VF_FIELD_STRING_ID, 0),
    field("places", VF_FIELD_STRING_ID, 4, "voxel_types"),
    field("next", VF_FIELD_STRING_ID, 8, "things"),
    field("stack", VF_FIELD_U32, 12),
};

void tables(Runner& t) {
    t.begin("content tables: rows of files, references, mistakes with a line");
    put(t, "pack/pack.toml", "name = \"demo\"\n");
    put(t, "pack/voxels/a.toml", "[clay]\ncolor = \"#aa5533\"\n");
    put(t, "pack/things/a.toml",
        "[brick]\nname = \"Brick\"\nplaces = \"clay\"\nstack = 16\n[axe]\nnext = \"brick\"\n");
    auto e = std::make_unique<VfEngine>();
    e->args.content = {std::string(kDir) + "/pack"};
    VF_CHECK(t, load_voxel_content(*e, e->args.content));
    std::string error;
    e->content.begin_registration();
    VF_CHECK(t, e->content.define("things", type("demo:thing", sizeof(Thing), kThing, 4), &error) == VF_OK);
    VF_CHECK(t, e->content.define("voxels", type("demo:bad", sizeof(Thing), kThing, 4), &error) != VF_OK);
    e->content.end_registration();
    VF_CHECK(t, load_content_tables(*e, &error));
    const ContentTable* table = e->content.find("things");
    VF_CHECK(t, table && table->names.size() == 2);
    if (!table || table->names.size() != 2) {
        return;
    }
    const auto row = [&](usize i) { return *reinterpret_cast<const Thing*>(table->row(i)); };
    VF_CHECK(t, strings::get(table->names[0]) == "demo:axe" && strings::get(table->names[1]) == "demo:brick");
    VF_CHECK(t, strings::get(row(0).next) == "demo:brick" && row(0).stack == 0);
    VF_CHECK(t, strings::get(row(1).places) == "demo:clay" && row(1).stack == 16);

    const struct {
        const char *text, *says;
    } wrong[] = {
        {"[pot]\nstack = 1\nplaces = \"mud\"\n", "b.toml:1"},
        {"[pot]\nnext = \"nobody\"\n", "b.toml:1"},
        {"[saw]\n\nstak = 1\n", "b.toml:3"},
        {"[saw]\nstack = \"many\"\n", "b.toml:2"},
        {"[axe]\nstack = 1\n", "axe"}, // twice
    };
    for (const auto& w : wrong) {
        put(t, "pack/things/b.toml", w.text);
        error.clear();
        const bool found = !load_content_tables(*e, &error) && error.find(w.says) != std::string::npos;
        VF_CHECK(t, found);
        if (!found) {
            std::printf("wanted %s, got: %s\n", w.says, error.c_str());
        }
        VF_CHECK(t, e->content.find("things")->names.size() == 2); // what was there stays
    }
    put(t, "pack/things/b.toml", "");

    t.begin("content: every block is a model");
    const entity::EntityModel* m = e->entities.models.find(strings::intern("block:demo:clay"));
    VF_CHECK(t, m && m->model.parts.size() == 1);
    if (m) {
        const voxel::Volume& v = m->model.parts[0].volume;
        VF_CHECK(t, v.get({0, 0, 0}) != 0 && v.get({15, 15, 15}) != 0 && v.get({16, 0, 0}) == 0);
        VF_CHECK(t, v.get({8, 8, 8}) == 0); // nobody sees the inside
    }
}

struct Data {
    u32 count[4];
    VfStringId name;
    f32 part;
};
const VfFieldDesc kData[] = {
    field("count", VF_FIELD_U32, 0, "", 4),
    field("name", VF_FIELD_STRING_ID, 16),
    field("part", VF_FIELD_F32, 20),
};

const ui::UiItem* find(const std::vector<ui::UiItem>& items, std::string_view id) {
    for (const ui::UiItem& i : items) {
        if (i.id == id) {
            return &i;
        }
    }
    return nullptr;
}

void screens(Runner& t) {
    t.begin("game screens: data, text, clicks, hints, sizes");
    put(t, "ui/bag.rml", R"rml(<rml><head><style>
        body { font-family: "Noto Sans"; font-size: 16dp; width: 100%; height: 100%; }
        div { display: block; } .slot { width: 40dp; height: 40dp; } .hint { display: none; }
        .slot:hover .hint { display: block; } #hidden { display: none; }
        #under { position: absolute; left: 0; top: 300dp; width: 200dp; height: 200dp; }
        #over { position: absolute; left: 0; top: 350dp; width: 300dp; height: 100dp; }
        #map { position: absolute; left: 400dp; top: 300dp; width: 100dp; height: 60dp; }
        #all { position: absolute; left: 0; top: 300dp; width: 200dp; height: 200dp; }
        </style></head><body data-model="demo:data">
        <div id="name">{{name}}</div><div id="part">{{part}}</div><div id="hidden">no</div>
        <div class="slot" data-for="c, i : count" data-attr-id="'slot_' + i"
            data-event-mousedown="run('bag.press', 'slot', i, 'button', ev.button, 'half', 0.5, 'who', name, 'shift', ev.shift_key)"
            data-event-mouseover="run_held(1, 'bag.spread', 'slot', i)">
            <span data-if="c &gt; 0">{{c}}</span><div class="hint">hint</div></div>
        <div id="under" sound="demo:tap" data-event-click="run('under')"/><div id="over" sound="demo:no"/>
        <div id="map" data-event-click="run_at('map.go', 'by', 2)"/>
        </body></rml>)rml");
    put(t, "ui/bad.rml", R"rml(<rml><body data-model="demo:data"><p>{{nothing}}</p></body></rml>)rml");
    reflect::TypeInfo info;
    std::string error;
    auto e = std::make_unique<VfEngine>();
    const VfTypeDesc desc = type("demo:data", sizeof(Data), kData, 3);
    VF_CHECK(t, reflect::type_from_desc(desc, &info, &error) == VF_OK);
    Data data{{3, 0, 64, 0}, strings::intern("Кирка"), 0.5f};
    ui::GameUi ui;
    VF_CHECK(t, ui.init(nullptr, nullptr, nullptr, &error));
    VF_CHECK(t, ui.bind(info, &data, &error));
    put(t, "ui/fonts/broken.ttf", "no font");
    const std::string font = std::string(kDir) + "/ui/fonts/broken.ttf";
    VF_CHECK(t, !ui.add_font(font, &error) && error.find("broken.ttf") != std::string::npos);
    const std::string dir = std::string(kDir) + "/ui/";
    VF_CHECK(t, !ui.open("none", dir + "none.rml", &error) && error.find("none.rml") != std::string::npos);
    VF_CHECK(t, !ui.open("bad", dir + "bad.rml", &error) && error.find("nothing") != std::string::npos);
    VF_CHECK(t, ui.open("bag", dir + "bag.rml", &error));
    ui.update(1280, 720);
    VF_CHECK(t, ui.items().empty()); // not shown yet
    ui.show("bag", true);
    ui.update(1280, 720);
    std::vector<ui::UiItem> items = ui.items();
    VF_CHECK(t, find(items, "name") && find(items, "name")->text == "Кирка" &&
                    find(items, "part")->text == "0.5");
    VF_CHECK(t, find(items, "slot_3") && find(items, "slot_3")->h == 40 && !find(items, "hidden"));

    VF_CHECK(t, ui.click("slot_2", 1, true, &error));
    std::vector<ui::UiCommand> asked = ui.take_commands();
    VF_CHECK(t, asked.size() == 1 && asked[0].name == "bag.press" &&
                    asked[0].args_json == R"({"slot":2,"button":1,"half":0.5,"who":"Кирка","shift":1})");
    VF_CHECK(t, ui.take_commands().empty());
    ui.update(1280, 720);
    const auto hints = [&] {
        usize n = 0;
        for (const ui::UiItem& i : ui.items()) {
            n += i.classes == "hint";
        }
        return n;
    };
    VF_CHECK(t, hints() == 1);
    ui.update(1920, 1080); // the mouse stays over the same slot
    VF_CHECK(t, hints() == 1 && find(ui.items(), "slot_3")->h == 60);
    ui.leave();
    ui.update(1920, 1080);
    VF_CHECK(t, hints() == 0);

    VF_CHECK(t, !ui.click("hidden", 0, false, &error) && !ui.click("nobody", 0, false, &error));
    VF_CHECK(t, ui.click("under", 0, false, &error)); // its middle is covered, its corner is not
    asked = ui.take_commands();
    VF_CHECK(t, asked.size() == 2 && asked[0].name == "under" && asked[0].args_json == "{}" &&
                    asked[1].name == "audio.play" && asked[1].args_json == R"({"sound":"demo:tap"})");
    VF_CHECK(t, ui.click("map", 0, false, &error)); // in dp, from the corner of the element
    asked = ui.take_commands();
    VF_CHECK(t, asked.size() == 1 && asked[0].args_json == R"({"by":2,"x":50,"y":30})");

    // Drawn over with the right button down: every slot on the way, once the button is up none.
    const auto over = [&](const char* id, bool down) {
        const ui::UiItem at = *find(ui.items(), id);
        ui::UiInput in;
        in.x = at.x + 35;
        in.y = at.y + 5;
        in.held[1] = down;
        ui.input(in);
        return ui.take_commands();
    };
    VF_CHECK(t, over("slot_0", false).empty() && over("slot_1", true).empty());
    asked = over("slot_2", true);
    VF_CHECK(t, asked.size() == 1 && asked[0].name == "bag.spread" && asked[0].args_json == R"({"slot":2})");
    VF_CHECK(t, over("slot_3", false).size() == 1 && over("slot_2", false).empty());

    data.count[1] = 7;
    ui.update(1280, 720);
    bool seen = false;
    for (const ui::UiItem& i : ui.items()) {
        seen |= i.text == "7";
    }
    VF_CHECK(t, seen);
    ui.show("bag", false);
    ui.update(1280, 720);
    VF_CHECK(t, ui.items().empty() && !ui.click("slot_2", 0, false, &error));
}

void typing(Runner& t) {
    t.begin("game screens: text fields and buttons without a mouse");
    put(t, "ui/form.rml", R"rml(<rml><head><style>
        body { font-family: "Noto Sans"; font-size: 16dp; width: 100%; height: 100%; }
        div { display: block; width: 100dp; height: 40dp; } input { display: block; width: 300dp; height: 30dp; }
        </style></head><body data-model="demo:data">
        <input type="text" id="who" maxlength="8" enter="ok" autofocus=""/><input type="text" id="seed" value="7"/>
        <div id="ok" data-event-click="run('new', 'name', typed('who'), 'seed', typed('seed'))">ok</div>
        <div id="back" data-event-click="run('back')">back</div><div>no button</div>
        </body></rml>)rml");
    reflect::TypeInfo info;
    std::string error;
    const VfTypeDesc desc = type("demo:data", sizeof(Data), kData, 3);
    VF_CHECK(t, reflect::type_from_desc(desc, &info, &error) == VF_OK);
    Data data{};
    ui::GameUi ui;
    VF_CHECK(t, ui.init(nullptr, nullptr, nullptr, &error) && ui.bind(info, &data, &error));
    VF_CHECK(t, ui.open("form", std::string(kDir) + "/ui/form.rml", &error));
    VF_CHECK(t, !ui.typing()); // nobody sees it
    ui.show("form", true);
    ui.update(1280, 720);
    VF_CHECK(t, ui.typing());
    ui.text("Мирx");
    ui.key(ui::UiKey::Backspace, false, false);
    ui.update(1280, 720);
    const std::vector<ui::UiItem> items = ui.items();
    const ui::UiItem* who = find(items, "who");
    VF_CHECK(t, who && who->field && who->text == "Мир");
    VF_CHECK(t, find(items, "seed") && find(items, "seed")->text == "7" && !find(items, "ok")->field);
    VF_CHECK(t, ui.take_commands().empty());
    ui.key(ui::UiKey::Enter, false, false);
    std::vector<ui::UiCommand> asked = ui.take_commands();
    VF_CHECK(t, asked.size() == 1 && asked[0].name == "new" &&
                    asked[0].args_json == R"({"name":"Мир","seed":"7"})");

    VF_CHECK(t, ui.type("who", "Долина ветров", false, &error)); // no longer than it may be
    ui.update(1280, 720);
    VF_CHECK(t, find(ui.items(), "who")->text == "Долина в");
    VF_CHECK(t, ui.type("seed", "42", true, &error) && ui.take_commands().empty()); // has no 'enter'
    VF_CHECK(t, !ui.type("ok", "x", false, &error) && !ui.type("nobody", "x", false, &error));
    ui.stop_typing();
    VF_CHECK(t, !ui.typing());
    ui.text("lost");
    ui.update(1280, 720);
    VF_CHECK(t, find(ui.items(), "seed")->text == "42");

    // A gamepad: down to the next button and no further.
    const auto press = [&] {
        ui::UiInput in;
        ui.mouse(&in.x, &in.y);
        in.held[0] = in.pressed[0] = true;
        ui.input(in);
        in.held[0] = in.pressed[0] = false;
        ui.input(in);
        const std::vector<ui::UiCommand> c = ui.take_commands();
        return c.empty() ? std::string() : c[0].name;
    };
    VF_CHECK(t, ui.hover("seed", &error));
    ui.go(0, 1);
    VF_CHECK(t, press() == "new");
    ui.go(0, 1);
    VF_CHECK(t, press() == "back");
    ui.go(0, 1);
    VF_CHECK(t, press() == "back");
    ui.go(0, -1);
    VF_CHECK(t, press() == "new");
    ui.go(0, -1);
    VF_CHECK(t, press().empty() && ui.typing()); // the field takes the keyboard
    ui.show("form", false);
    ui.update(1280, 720);
    VF_CHECK(t, !ui.typing());
}

} // namespace

void run_game_ui_tests(vf::test::Runner& t) {
    typing(t);
    tables(t);
    screens(t);
    screens(t); // after a reload: the library starts again
}
