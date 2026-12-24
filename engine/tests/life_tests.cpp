// Blocks that change by themselves (engine/src/sim/life, app/life) and what chunks sleep through.
#include "app/engine.h"
#include "entity/state_file.h"
#include "test.h"
#include "world/region_file.h"

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    bool ok = false;

    explicit World(u32 threads = 1) {
        e.args.tick_rate = 30;
        e.world_seed = 11;
        e.tick = 100;
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        const std::string packs[] = {"engine/tests/content/life"};
        ok = load_voxel_content(e, packs);
        for (i32 i = 0; i < 18; ++i) {
            e.voxels.world.create_chunk({i % 3 - 1, i / 9, i / 3 % 3 - 1});
        }
        fill({{-32, 0, -32}, {63, 1, 63}}, "life:dirt");
        run(1);
    }
    u32 state(const std::string& name) {
        world::VoxelState s = 0;
        std::string error;
        ok = ok && e.voxels.registry.find_state(name, &s, &error);
        return s;
    }
    void fill(IBox box, const std::string& name) {
        world::EditBuffer edits;
        edits.fill({box, world::kBlocks, state(name)});
        const world::EditBuffer* list[] = {&edits};
        (void)apply_voxel_edits(e, list);
    }
    void put(IVec3 p, const std::string& name) { fill({p, p}, name); }
    std::string at(IVec3 p) {
        u32 s = 0;
        return e.voxels.world.get(p, world::kBlocks, &s) ? e.voxels.registry.state_name(s) : "not loaded";
    }
    u32 count(IBox box, const std::string& type) {
        u32 n = 0;
        for (i32 y = box.min.y; y <= box.max.y; ++y) {
            for (i32 z = box.min.z; z <= box.max.z; ++z) {
                for (i32 x = box.min.x; x <= box.max.x; ++x) {
                    n += at({x, y, z}).starts_with(type) ? 1 : 0;
                }
            }
        }
        return n;
    }
    void run(u32 ticks) {
        for (u32 i = 0; i < ticks; ++i) {
            ++e.tick;
            e.events.begin_tick(e.tick);
            begin_entity_tick(e);
            run_fluids(e);
            run_life(e);
        }
    }
    u64 hash() { return e.voxels.world.hash(); }
};

const IBox kField{{0, 2, 0}, {15, 2, 15}};

void grows(Runner& t) {
    t.begin("life: plants grow by their conditions");
    World w;
    VF_CHECK(t, w.ok);
    w.fill(kField, "life:wheat");
    w.run(60 * 30); // a minute: about one step
    const u32 young = w.count(kField, "life:wheat[age=0]"), first = w.count(kField, "life:wheat[age=1]");
    VF_CHECK(t, young > 60 && young < 130); // 256 / e = 94
    VF_CHECK(t, first > 60 && first < 130);
    w.run(600 * 30);
    VF_CHECK(t, w.count(kField, "life:wheat[age=3]") > 245);

    World dark; // under a roof, and with a lamp
    dark.fill({{-32, 6, -32}, {63, 6, 63}}, "life:stone");
    dark.put({4, 2, 4}, "life:wheat");
    dark.put({24, 2, 24}, "life:wheat");
    dark.put({25, 2, 24}, "life:lamp");
    dark.put({4, 2, 20}, "life:wheat");
    dark.put({4, 1, 20}, "life:stone"); // no soil
    dark.run(900 * 30);
    VF_CHECK(t, dark.at({4, 2, 4}) == "life:wheat[age=0]");
    VF_CHECK(t, dark.at({24, 2, 24}) == "life:wheat[age=3]");
    VF_CHECK(t, dark.at({4, 2, 20}) == "life:wheat[age=0]");

    World wet;
    wet.put({0, 1, 0}, "life:water");
    wet.put({2, 2, 0}, "life:sprout");
    wet.put({9, 2, 0}, "life:sprout");
    wet.run(200 * 30);
    VF_CHECK(t, wet.at({2, 2, 0}) == "life:sprout[age=1]");
    VF_CHECK(t, wet.at({9, 2, 0}) == "life:sprout[age=0]");
}

void sleeps(Runner& t) {
    t.begin("life: a chunk makes up for what it slept through");
    World near, away;
    for (World* w : {&near, &away}) {
        w->fill(kField, "life:wheat");
        w->put({20, 2, 20}, "life:sapling");
        w->run(100);
    }
    near.run(4000);
    away.run(1);
    away.e.voxels.world.park_chunk(away.e.voxels.world.find_chunk({0, 0, 0}));
    away.run(3000);
    VF_CHECK(t, away.at({0, 2, 0}) == "not loaded");
    VF_CHECK(t, away.e.voxels.world.unpark_chunk({0, 0, 0}));
    away.run(999);
    const bool same = near.hash() == away.hash();
    VF_CHECK(t, same);
    VF_CHECK(t, near.count(kField, "life:wheat[age=0]") < 30);
    // The game hears of it.
    u32 n = 0;
    const EventChannel& loaded = *away.e.events.find(VF_EVENT_CHUNK_LOADED);
    VF_CHECK(t, loaded.sent_total == 19);
    (void)away.e.events.read(loaded, 0, &n);
    VF_CHECK(t, away.e.events.find(VF_EVENT_CHUNK_UNLOADED)->sent_total == 1);
}

void trees(Runner& t) {
    t.begin("life: saplings become trees, leaves fall without a log");
    World w;
    w.put({8, 2, 8}, "life:sapling");
    w.put({20, 2, 8}, "life:sapling");
    w.put({20, 4, 8}, "life:stone"); // no room for the trunk
    w.run(400 * 30);
    VF_CHECK(t, w.at({8, 2, 8}) == "life:log" && w.at({8, 5, 8}) == "life:log");
    const IBox crown{{6, 4, 6}, {10, 7, 10}};
    VF_CHECK(t, w.count(crown, "life:leaves") == 13);
    VF_CHECK(t, w.at({20, 2, 8}) == "life:sapling");
    VF_CHECK(t, w.e.voxels.living.no_room > 0 && w.e.voxels.living.grown_total == 1);
    w.run(100 * 30);
    VF_CHECK(t, w.count(crown, "life:leaves") == 13); // nobody touched it
    w.put({8, 2, 8}, "core:air");
    w.run(100 * 30);
    VF_CHECK(t, w.count(crown, "life:leaves") == 13); // still on the trunk
    w.fill({{8, 2, 8}, {8, 5, 8}}, "core:air");
    w.run(100 * 30);
    VF_CHECK(t, w.count(crown, "life:leaves") == 0);
}

void burns(Runner& t) {
    t.begin("life: fire spreads and ends, grass covers earth");
    World w;
    w.fill({{4, 2, 4}, {9, 5, 9}}, "life:leaves");
    w.fill({{4, 2, 4}, {4, 5, 9}}, "life:log");
    w.put({10, 2, 6}, "life:fire");
    w.put({30, 2, 30}, "life:fire"); // on bare earth
    w.run(20 * 30);
    VF_CHECK(t, w.at({30, 2, 30}) == "core:air");
    w.run(600 * 30);
    VF_CHECK(t, w.count({{0, 2, 0}, {31, 12, 31}}, "life:fire") == 0);
    VF_CHECK(t, w.count({{4, 2, 4}, {9, 5, 9}}, "life:leaves") < 100);
    VF_CHECK(t, w.count({{-32, 0, -32}, {63, 1, 63}}, "life:dirt") == 96 * 96 * 2);

    World lava;
    lava.fill({{4, 1, 4}, {5, 1, 5}}, "life:lava");
    lava.fill({{7, 2, 3}, {8, 4, 6}}, "life:leaves");
    lava.put({9, 2, 4}, "life:log");
    u32 seen = 0;
    for (u32 i = 0; i < 100 && seen == 0; ++i) {
        lava.run(32);
        seen = lava.count({{2, 1, 2}, {10, 6, 8}}, "life:fire");
    }
    VF_CHECK(t, seen > 0);

    World grass;
    grass.put({8, 1, 8}, "life:grass");
    grass.put({-9, 1, 8}, "life:grass");
    grass.put({-9, 2, 8}, "life:stone");
    grass.run(400 * 30);
    VF_CHECK(t, grass.count({{0, 1, 0}, {16, 1, 16}}, "life:grass") > 20);
    VF_CHECK(t, grass.at({-9, 1, 8}) == "life:dirt" || grass.at({-10, 1, 8}) == "life:grass");
}

void threads(Runner& t) {
    t.begin("life: the same on any number of threads");
    u64 hashes[2] = {};
    for (u32 k = 0; k < 2; ++k) {
        World w(k == 0 ? 1 : 4);
        w.fill({{-20, 2, -20}, {50, 2, 50}}, "life:wheat");
        w.fill({{-20, 2, 10}, {50, 6, 14}}, "life:leaves");
        w.fill({{-20, 1, -20}, {50, 1, 0}}, "life:grass");
        w.put({10, 7, 12}, "life:fire");
        w.put({30, 2, 5}, "life:sapling");
        w.run(3000);
        hashes[k] = w.hash();
    }
    VF_CHECK(t, hashes[0] == hashes[1]);
    World h;
    h.fill(kField, "life:wheat");
    const HurryResult r = hurry_life(h.e, {{0, 0, 0}, {7, 9, 31}}, 3000);
    VF_CHECK(t, r.changed == 128);
    VF_CHECK(t, h.count({{0, 2, 0}, {7, 2, 15}}, "life:wheat[age=3]") == 128);
    VF_CHECK(t, h.count({{8, 2, 0}, {15, 2, 15}}, "life:wheat[age=0]") == 128);
}

void errors(Runner& t) {
    t.begin("life: rules that make no sense are errors");
    const auto load = [&](const std::string& changes) {
        world::ContentPack pack;
        pack.manifest = {"pack.toml", "name = \"p\"\n"};
        pack.voxels.push_back(
            {"a.toml", "[a]\nproperties = { age = [0, 1] }\ndefault = { age = 0 }\nchanges = [" + changes +
                           "]\n[b]\ntags = [\"t\"]\n"});
        const world::ContentPack packs[] = {pack};
        world::VoxelRegistry registry;
        std::vector<std::string> found;
        sim::Life life;
        if (world::load_voxel_types(packs, &registry, &found)) {
            (void)life.load(registry, 30, &found);
        }
        return found.empty() ? std::string() : found[0];
    };
    VF_CHECK(t, load("{ every = 5, next = \"age\", on = \"t\", near = \"p:b\" }").empty());
    VF_CHECK(t, load("{ every = 5, without = \"t\" }").empty());
    VF_CHECK(t, load("{ next = \"age\" }").find("a.toml:4") != std::string::npos);
    VF_CHECK(t, load("{ every = 5 }").find("exactly one") != std::string::npos);
    VF_CHECK(t, load("{ every = 5, next = \"size\" }").find("unknown property 'size'") != std::string::npos);
    VF_CHECK(t, load("{ every = 5, to = \"p:c\" }").find("a.toml:4") != std::string::npos);
    VF_CHECK(t,
             load("{ every = 5, to = \"p:b\", on = \"soil\" }").find("no tag 'soil'") != std::string::npos);
    VF_CHECK(t,
             load("{ every = 5, next = \"age\", when = { age = 7 } }").find("'when'") != std::string::npos);
    VF_CHECK(t, load("{ every = 5, without = \"t\", light = 3 }").find("'without'") != std::string::npos);
}

void formats(Runner& t) {
    t.begin("life: saves keep the time of sleep, old ones are read");
    World w;
    const world::EncodeContext ctx{&w.e.voxels.registry, {}};
    world::ChunkSnapshot chunk{{1, 2, 3}, 777, {}};
    const world::ChunkSnapshot* chunks[] = {&chunk};
    std::string file, error;
    u32 n = 0;
    VF_CHECK(t, world::encode_region(ctx, {0, 0, 0}, chunks, {}, &file, &n, &error));
    const auto decode = [&](const std::string& data, world::DecodedRegion* out) {
        return world::decode_region({&w.e.voxels.registry, &w.e.voxels.channels, false}, {0, 0, 0}, data, out,
                                    &error);
    };
    world::DecodedRegion now;
    VF_CHECK(t, decode(file, &now) && now.chunks.size() == 1 && now.chunks[0]->lived() == 777);
    file[4] = 1; // version 1 ends before the ticks; what is behind them was never read
    world::DecodedRegion old;
    VF_CHECK(t, decode(file, &old) && old.chunks.size() == 1 && old.chunks[0]->lived() == 0);

    entity::WorldState s;
    auto list = std::make_shared<std::vector<entity::StoredEntity>>();
    list->push_back({5, 1234, {}, {}});
    s.asleep.emplace_back(0, list);
    entity::WorldState back;
    std::vector<std::string> missing;
    VF_CHECK(t, entity::decode_state(entity::encode_state(s, w.e.voxels.registry), w.e.voxels.registry, &back,
                                     &missing, &error));
    VF_CHECK(t, back.asleep.size() == 1 && back.asleep[0].second->at(0).since == 1234);
}

void old_field(Runner& t) {
    t.begin("life: a save with sleepers (engine/tests/saves/format_2_lived)");
    World w;
    LoadReport report;
    std::string error;
    VF_CHECK(t, load_world(w.e, "engine/tests/saves/format_2_lived", true, &report, &error) == VF_OK);
    VF_CHECK(t, error.empty() && w.e.tick > 9000 && w.e.entities.sleep.count() == 1);
    VF_CHECK(t, w.e.voxels.world.unpark_chunk({0, 0, 0}) || w.at({0, 2, 0}) != "not loaded");
    w.run(33);
    VF_CHECK(t, w.count(kField, "life:wheat[age=3]") > 150); // slept 9000 ticks
    VF_CHECK(t, w.e.events.find(VF_EVENT_WOKE)->sent_total == 1);
}

} // namespace

void run_life_tests(Runner& t) {
    grows(t);
    sleeps(t);
    trees(t);
    burns(t);
    threads(t);
    errors(t);
    formats(t);
    old_field(t);
}
