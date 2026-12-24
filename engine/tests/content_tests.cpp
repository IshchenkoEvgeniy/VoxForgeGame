// Content packs while the engine runs (engine/src/app/content_reload.h).
#include "app/content_reload.h"
#include "app/engine.h"
#include "app/voxels.h"
#include "command/commands.h"
#include "core/strings.h"
#include "platform/platform.h"
#include "test.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>

namespace {

using namespace vf;
using vf::test::Runner;

const std::string kDir = "build/test_tmp/content";

constexpr const char* kBlocks = "[stone]\nhardness = 4\n"
                                "[log]\nproperties = { axis = [\"x\", \"y\"] }\ndefault = { axis = \"y\" }\n"
                                "[moss]\ncolor = \"#00ff00\"\n";

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    ContentReport report;
    std::vector<std::string> errors;
    std::string error;

    explicit World(const std::string& blocks = kBlocks) {
        e.args.tick_rate = 30;
        e.args.content = {kDir + "/base"};
        e.dt = 1.0f / 30;
        e.jobs.start(4);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        write("pack.toml", "name = \"base\"\nversion = \"1.2.0\"\n");
        write("voxels/blocks.toml", blocks);
        write("sounds/s.toml", "");
        write("particles/p.toml", "");
        if (!load_voxel_content(e, std::vector<std::string>(e.args.content))) {
            errors.push_back("content");
        }
        for (i32 i = 0; i < 4; ++i) {
            e.voxels.world.create_chunk({i, 0, 0});
        }
    }
    static void write(const std::string& file, const std::string& text) {
        const std::string path = kDir + "/base/" + file;
        std::string why;
        (void)platform::dir_create_all(path.substr(0, path.find_last_of('/')));
        (void)platform::file_write_atomic(path, text, &why);
    }
    u32 state(const std::string& name) {
        world::VoxelState s = 0;
        return e.voxels.registry.find_state(name, &s, &error) ? s : ~0u;
    }
    void put(IVec3 at, u32 state) { (void)e.voxels.world.set(at, world::kBlocks, state); }
    std::string at(IVec3 p) {
        u32 s = 0;
        (void)e.voxels.world.get(p, world::kBlocks, &s);
        return e.voxels.registry.state_name(s);
    }
    bool reload(bool check = false) {
        report = {};
        errors.clear();
        return reload_content(e, check, &report, &errors);
    }
    bool wrong(const std::string& what) {
        return std::ranges::any_of(errors, [&](const auto& s) { return s.find(what) != std::string::npos; });
    }
};

void numbers(Runner& t) {
    t.begin("content: a reload keeps the numbers of the states");
    World w;
    VF_CHECK(t, w.errors.empty());
    const u32 stone = w.state("base:stone"), log = w.state("base:log[axis=x]");
    w.put({1, 1, 1}, stone);
    w.put({2, 1, 1}, log);
    World::write("voxels/a.toml", "[aaa]\nhardness = 1\n"); // sorted before all others
    World::write("voxels/blocks.toml", std::string(kBlocks) + "[zzz]\n");
    VF_CHECK(t, w.reload() && w.report.added.size() == 2 && w.report.moved == 0);
    VF_CHECK(t, w.state("base:stone") == stone && w.state("base:log[axis=x]") == log);
    VF_CHECK(t, w.state("base:aaa") > w.state("base:moss") && w.at({2, 1, 1}) == "base:log[axis=x]");
    VF_CHECK(t, w.e.packs.epoch == 1 && w.e.voxels.light.size() == w.e.voxels.registry.state_count());
    VF_CHECK(t, w.e.entities.models.find(strings::intern("block:base:aaa")) != nullptr);
    World::write("voxels/a.toml", "");
}

void failures(Runner& t) {
    t.begin("content: an error changes nothing and names file and line");
    World w;
    const u32 moss = w.state("base:moss"), count = w.e.voxels.registry.state_count();
    World::write("voxels/blocks.toml", "[stone]\nhardness = 1\n\n[moss]\nhardnes = 1\n");
    VF_CHECK(t, !w.reload() && w.wrong("blocks.toml:5: unknown key 'hardnes'"));
    VF_CHECK(t, w.state("base:moss") == moss && w.e.voxels.registry.state_count() == count);
    World::write("voxels/blocks.toml", "[stone]\nhardness = 1\n");
    World::write("particles/p.toml", "[dust]\nwrong = 1\n"); // a later loader fails
    VF_CHECK(t, !w.reload() && w.wrong("p.toml"));
    VF_CHECK(t, w.state("base:moss") == moss && w.e.voxels.registry.find_type("base:stone")->hardness == 4);
    World::write("particles/p.toml", "");
    VF_CHECK(t, w.reload(true) && w.state("base:moss") == moss && w.e.packs.epoch == 0); // only a check
}

void lost(Runner& t) {
    t.begin("content: a type that is gone stays as a placeholder and comes back");
    World w;
    const u32 log = w.state("base:log[axis=x]");
    w.put({3, 1, 1}, log);
    World::write("voxels/blocks.toml", "[stone]\n");
    VF_CHECK(t, w.reload() && w.report.lost.size() == 2);
    VF_CHECK(t, w.at({3, 1, 1}) == "base:log[axis=x]" && w.state("base:log") == ~0u);
    VF_CHECK(t, w.error.find("not in the content any more") != std::string::npos);
    VF_CHECK(t, !w.e.voxels.registry.find_type("base:log") &&
                    w.e.voxels.registry.type_of(static_cast<u16>(log)).lost);
    VF_CHECK(t, w.reload() && w.report.lost.empty()); // told once
    World::write("voxels/blocks.toml", kBlocks);
    VF_CHECK(t, w.reload() && w.report.back.size() == 2 && w.state("base:log[axis=x]") == log);
}

void moved(Runner& t) {
    t.begin("content: a type with other properties is renumbered everywhere");
    World w;
    const u32 log = w.state("base:log[axis=x]");
    w.put({4, 1, 1}, log);
    w.put({40, 1, 1}, w.state("base:log"));
    struct Tool {
        u32 of = 0;
        u32 parts[2] = {};
    };
    const auto text = [](const char* c) { return VfStr{c, static_cast<u32>(std::strlen(c))}; };
    VfFieldDesc fields[2] = {};
    fields[0].name = text("of");
    fields[0].type = VF_FIELD_VOXEL_STATE;
    fields[0].array_len = 1;
    fields[1] = fields[0];
    fields[1].name = text("parts");
    fields[1].offset = offsetof(Tool, parts);
    fields[1].array_len = 2;
    VfTypeDesc desc{};
    desc.struct_size = sizeof(desc);
    desc.version = 1;
    desc.name = text("t:tool");
    desc.size = sizeof(Tool);
    desc.align = alignof(Tool);
    desc.fields = fields;
    desc.field_count = 2;
    VfComponentId tool = 0;
    VfResourceId kept = 0;
    VF_CHECK(t, w.e.world.register_component(desc, &tool, &w.error) == VF_OK);
    const Tool value{log, {0, log}};
    VF_CHECK(t, w.e.resources.add(desc, &value, &kept, &w.error) == VF_OK);
    VfEntity ids[2];
    w.e.world.create(2, ids);
    for (const VfEntity id : ids) {
        w.e.world.set(id, *w.e.world.component(tool), &value);
    }
    w.e.entities.sleep.put(w.e.world, ids[1], 7, {0, 0, 0}, entity_references(w.e));
    World::write(
        "voxels/blocks.toml",
        "[log]\nproperties = { axis = [\"x\", \"y\"], wet = [false, true] }\ndefault = { axis = \"y\" }\n"
        "[stone]\n");
    VF_CHECK(t, w.reload() && w.report.moved == 2);
    VF_CHECK(t, w.at({4, 1, 1}) == "base:log[axis=x,wet=false]");
    VF_CHECK(t, w.at({40, 1, 1}) == "base:log[axis=y,wet=false]");
    VF_CHECK(t, !w.e.voxels.registry.is_state(log) && w.state("base:log[axis=x]") != log);
    const u32 now = w.state("base:log[axis=x]");
    const auto right = [&](const void* p) {
        const auto* v = static_cast<const Tool*>(p);
        return v->of == now && v->parts[0] == 0 && v->parts[1] == now;
    };
    VF_CHECK(t, right(w.e.world.get(ids[0], *w.e.world.component(tool))));
    VF_CHECK(t, right(w.e.resources.get(kept)->data));
    const auto asleep = w.e.entities.sleep.all();
    VF_CHECK(t, asleep.size() == 1 && right(asleep[0].second->front().bytes.data()));
    VF_CHECK(t, w.reload() && w.report.moved == 0);
}

void saves(Runner& t) {
    t.begin("content: a save outlives a type that is gone");
    const std::string dir = kDir + "/save";
    LoadReport r;
    {
        World w;
        w.put({5, 1, 1}, w.state("base:log[axis=x]"));
        w.put({6, 1, 1}, w.state("base:stone"));
        VF_CHECK(t, start_world_save(w.e, dir, true, false, &w.error) == VF_OK);
    }
    {
        World w("[stone]\n[extra]\n");
        VF_CHECK(t, load_world(w.e, dir, false, &r, &w.error) == VF_OK);
        VF_CHECK(t, r.lost.size() == 1 && r.lost[0] == "base:log[axis=x]" && r.missing.empty());
        VF_CHECK(t, w.at({5, 1, 1}) == "base:log[axis=x]" && w.at({6, 1, 1}) == "base:stone");
        VF_CHECK(t, r.manifest.packs.size() == 1 && r.manifest.packs[0].version == "1.2.0");
        VF_CHECK(t, start_world_save(w.e, dir, true, false, &w.error) == VF_OK);
    }
    World w;
    VF_CHECK(t, load_world(w.e, dir, false, &r, &w.error) == VF_OK && r.lost.empty());
    VF_CHECK(t, w.at({5, 1, 1}) == "base:log[axis=x]" && w.state("base:log[axis=x]") != ~0u);
}

void order(Runner& t) {
    t.begin("content: packs come after those they depend on; versions are compared");
    const auto pack = [](const char* name, const char* version, const std::string& depends) {
        world::ContentPack p;
        p.name = name;
        p.version = version;
        p.manifest = {std::string(name) + ".toml",
                      std::string("name = \"") + name + "\"\ndepends = [" + depends + "]"};
        return p;
    };
    std::vector<std::string> errors;
    std::vector<world::ContentPack> all{pack("c", "", ""), pack("a", "", "\"c >= 0.9\""), pack("b", "1", "")};
    all[0].version = "0.10";
    VF_CHECK(t, world::order_content_packs(&all, &errors) && errors.empty());
    VF_CHECK(t, all[0].name == "b" && all[1].name == "c" && all[2].name == "a");
    all = {pack("a", "1", "\"b >= 1.1\""), pack("b", "1.0.9", "")};
    VF_CHECK(t, !world::order_content_packs(&all, &errors) &&
                    errors[0].find("a.toml:2: pack 'a' depends on 'b', version 1.1") != std::string::npos);
    errors.clear();
    all = {pack("a", "1", "\"b\""), pack("b", "1", "\"a\"")};
    VF_CHECK(t, !world::order_content_packs(&all, &errors) &&
                    errors[0].find("circle: a, b") != std::string::npos);
    VF_CHECK(t, world::compare_versions("1.10", "1.9.2") == 1 && world::compare_versions("1", "1.0.0") == 0);
}

void watching(Runner& t) {
    t.begin("content: a changed file is read by itself");
    World w;
    register_builtin_commands(w.e);
    w.e.packs.watch = true;
    const auto wait = [&](u32 reloads) {
        for (int i = 0; i < 400 && w.e.packs.reloads < reloads; ++i) {
            watch_content(w.e);
            platform::sleep_ns(5'000'000);
        }
        return w.e.packs.reloads;
    };
    for (int i = 0; i < 400 && !w.e.packs.has_known; ++i) {
        watch_content(w.e);
        platform::sleep_ns(5'000'000);
    }
    VF_CHECK(t, w.e.packs.has_known);
    World::write("voxels/blocks.toml", std::string(kBlocks) + "[fresh]\n");
    VF_CHECK(t, wait(1) == 1 && w.state("base:fresh") != ~0u);
}

} // namespace

void run_content_tests(Runner& t) {
    numbers(t);
    failures(t);
    lost(t);
    moved(t);
    saves(t);
    order(t);
    watching(t);
}
