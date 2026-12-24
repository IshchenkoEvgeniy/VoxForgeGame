// Creatures: senses, behaviour, appearing (engine/src/app/creatures.h).
#include "app/creatures.h"
#include "app/day.h"
#include "app/engine.h"
#include "core/strings.h"
#include "test.h"

#include <cmath>
#include <memory>
#include <string>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    bool ok = false;

    explicit World(u32 threads = 1) {
        e.args.tick_rate = 30;
        e.args.content = {"engine/tests/content/life"};
        e.dt = 1.0f / 30;
        e.world_seed = 5;
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        register_day(e);
        std::string error;
        ok = load_voxel_content(e, e.args.content) && load_creatures(e, &error);
        for (i32 i = 0; i < 25; ++i) {
            e.voxels.world.create_chunk({i % 5 - 2, 0, i / 5 - 2});
        }
        fill({{-64, 0, -64}, {95, 1, 95}}, "life:dirt");
    }
    void fill(IBox box, const std::string& name) {
        world::VoxelState s = 0;
        std::string error;
        ok = ok && e.voxels.registry.find_state(name, &s, &error);
        world::EditBuffer edits;
        edits.fill({box, world::kBlocks, s});
        const world::EditBuffer* list[] = {&edits};
        (void)apply_voxel_edits(e, list);
    }
    template <class T> T* get(VfEntity id, VfComponentId c) {
        return static_cast<T*>(const_cast<void*>(e.world.get(id, *e.world.component(c))));
    }
    VfMind& mind(VfEntity id) { return *get<VfMind>(id, e.creatures.mind); }
    VfDVec3 at(VfEntity id) { return get<VfTransform>(id, e.entities.transform)->pos; }
    std::string doing(VfEntity id) { return std::string(strings::get(mind(id).doing)); }
    f64 apart(VfEntity a, VfEntity b) { return std::hypot(at(a).x - at(b).x, at(a).z - at(b).z); }
    VfEntity spawn(const std::string& kind, VfDVec3 pos, f32 yaw = 0) {
        std::string error;
        const VfEntity id = spawn_creature(e, e.creatures.kinds.at("life:" + kind), pos, yaw, &error);
        ok = ok && id != 0;
        return id;
    }
    VfEntity hero(VfDVec3 pos, VfVec3 velocity = {}) {
        VfEntity id = 0;
        e.world.create(1, &id);
        const VfTransform t{pos, {}, 1};
        const VfVelocity v{velocity, 0};
        const VfBody body{0.6f, 1.8f, 0.6f, 24, 3, 0, 0};
        const VfSide side{strings::intern("hunter"), 1, 1};
        e.world.set(id, *e.world.component(e.entities.transform), &t);
        e.world.set(id, *e.world.component(e.entities.velocity), &v);
        e.world.set(id, *e.world.component(e.entities.body), &body);
        e.world.set(id, *e.world.component(e.creatures.side), &side);
        e.world.set(id, *e.world.component(e.entities.awake), nullptr);
        return id;
    }
    template <class T> void send(VfEventId id, const T& ev) {
        e.events.begin_merge(e.tick);
        (void)e.events.append(*e.events.get(id), &ev, 1);
        e.events.end_merge();
    }
    void run(u32 ticks, bool spawns = false) {
        for (u32 i = 0; i < ticks; ++i) {
            e.events.begin_tick(++e.tick);
            begin_entity_tick(e);
            if (spawns) {
                run_spawns(e);
            }
            e.systems.run_phase(e, VF_PHASE_POST_TICK, e.tick, e.dt);
        }
    }
};

void senses(Runner& t) {
    t.begin("creatures: see in front of them, not through walls, hear steps and noises");
    World w;
    const VfEntity wolf = w.spawn("wolf", {0.5, 2, 0.5}); // looks to +Z
    const VfEntity hero = w.hero({0.5, 2, 12.5});
    w.run(10);
    VF_CHECK(t, w.ok && w.mind(wolf).target == hero && (w.mind(wolf).flags & VF_MIND_SEES) != 0);
    VF_CHECK(t, w.doing(wolf) == "chase");

    World behind;
    const VfEntity back = behind.spawn("wolf", {0.5, 2, 0.5}, 180);
    const VfEntity quiet = behind.hero({0.5, 2, 12.5});
    behind.get<VfVelocity>(quiet, behind.e.entities.velocity)->linear = {0, 0, 0};
    behind.get<VfMind>(back, behind.e.creatures.mind)->flags |= 0;
    behind.run(8);
    VF_CHECK(t, behind.mind(back).target == 0);
    behind.send(behind.e.creatures.noise, VfNoise{behind.at(quiet), quiet, 5, 0}); // too far
    behind.run(1);
    VF_CHECK(t, behind.mind(back).target == 0);
    behind.send(behind.e.creatures.noise, VfNoise{behind.at(quiet), quiet, 15, 0});
    behind.run(1);
    VF_CHECK(t, behind.mind(back).target == quiet && (behind.mind(back).flags & VF_MIND_HEARS) != 0);

    for (const f32 loud : {1.0f, 0.0f}) { // walks, sneaks
        World steps;
        const VfEntity ears = steps.spawn("wolf", {0.5, 2, 0.5}, 180);
        const VfEntity foot = steps.hero({6.5, 2, 5.5});
        steps.get<VfSide>(foot, steps.e.creatures.side)->loud = loud;
        bool heard = false;
        for (int i = 0; i < 12; ++i) {
            steps.get<VfVelocity>(foot, steps.e.entities.velocity)->linear.x = i % 2 == 0 ? 5.0f : -5.0f;
            steps.get<VfMind>(ears, steps.e.creatures.mind);
            steps.get<VfTransform>(ears, steps.e.entities.transform)->rot.y = 180;
            steps.run(1);
            heard = heard || steps.mind(ears).target == foot;
        }
        VF_CHECK(t, heard == (loud > 0));
    }

    World wall;
    wall.fill({{-20, 2, 6}, {20, 5, 6}}, "life:stone");
    const VfEntity blind = wall.spawn("archer", {0.5, 2, 0.5});
    (void)wall.hero({0.5, 2, 12.5});
    wall.run(20);
    VF_CHECK(t, wall.mind(blind).target == 0 && wall.doing(blind).empty());
    wall.fill({{-20, 2, 6}, {20, 5, 6}}, "life:wheat"); // a plant does not hide
    wall.run(20);
    VF_CHECK(t, wall.mind(blind).target != 0);

    World night;
    VfDay* day = day_of(night.e);
    day->on = 1;
    day->hour = 0;
    day->daylight = 0;
    const VfEntity owl = night.spawn("wolf", {0.5, 2, 0.5});
    (void)night.hero({0.5, 2, 14.5}); // 14 m: sees 20 by day, 10 in the dark
    night.run(7);
    VF_CHECK(t, night.mind(owl).target == 0);
    day->daylight = 1;
    night.run(12);
    VF_CHECK(t, night.mind(owl).target != 0);
}

void behaves(Runner& t) {
    t.begin("creatures: flee, chase, keep their distance, search and lose");
    World w;
    const VfEntity sheep = w.spawn("sheep", {0.5, 2, 0.5});
    w.run(30);
    VF_CHECK(t, w.ok && w.doing(sheep) == "wander");
    const VfDVec3 s = w.at(sheep);
    const VfEntity hero = w.hero({s.x + 5, 2, s.z + 1});
    w.run(90);
    VF_CHECK(t, w.apart(sheep, hero) > 11);
    w.run(200);
    VF_CHECK(t, w.doing(sheep) == "wander" && w.apart(sheep, hero) > 8);

    World hit; // struck from behind a wall of nothing: it knows by whom
    const VfEntity calm = hit.spawn("sheep", {0.5, 2, 0.5});
    const VfEntity far = hit.hero({0.5, 2, 16.5});
    hit.run(20);
    VF_CHECK(t, hit.doing(calm) == "wander");
    hit.send(hit.e.creatures.scare, VfScare{calm, far, 3, 0});
    hit.run(1);
    VF_CHECK(t, hit.doing(calm) == "flee" && hit.mind(calm).target == far);
    hit.run(150);
    VF_CHECK(t, hit.doing(calm) == "wander" && hit.apart(calm, far) > 18);

    World hunt;
    const VfEntity wolf = hunt.spawn("wolf", {0.5, 2, 0.5});
    const VfEntity prey = hunt.hero({0.5, 2, 14.5});
    hunt.run(150);
    VF_CHECK(t, hunt.apart(wolf, prey) < 1.8 && (hunt.mind(wolf).flags & VF_MIND_CLOSE) != 0);
    const VfDVec3 last = hunt.at(prey); // gone: it searches, then gives up
    hunt.get<VfTransform>(prey, hunt.e.entities.transform)->pos = {60.5, 2, 60.5};
    hunt.run(150);
    VF_CHECK(t, hunt.doing(wolf) == "search");
    VF_CHECK(t, std::hypot(hunt.at(wolf).x - last.x, hunt.at(wolf).z - last.z) < 9);
    hunt.run(200);
    VF_CHECK(t, hunt.doing(wolf) == "sleep"); // the clock stands at noon

    World shoot;
    const VfEntity archer = shoot.spawn("archer", {0.5, 2, 0.5});
    const VfEntity mark = shoot.hero({0.5, 2, 3.5});
    shoot.run(120);
    VF_CHECK(t, shoot.apart(archer, mark) > 5.5 && shoot.apart(archer, mark) < 10.5);
    shoot.get<VfTransform>(mark, shoot.e.entities.transform)->pos.z += 14;
    shoot.run(150);
    VF_CHECK(t, shoot.apart(archer, mark) > 5.5 && shoot.apart(archer, mark) < 10.5);
}

void packs(Runner& t) {
    t.begin("creatures: call each other and come from all sides");
    World w;
    VfEntity wolves[4];
    wolves[0] = w.spawn("wolf", {0.5, 2, 0.5});
    for (u32 i = 1; i < 4; ++i) { // they look away
        wolves[i] = w.spawn("wolf", {static_cast<f64>(i) * 2 + 0.5, 2, -3.5}, 180);
    }
    const VfEntity hero = w.hero({0.5, 2, 13.5});
    w.run(12);
    u32 told = 0;
    for (const VfEntity id : wolves) {
        told += w.mind(id).target == hero ? 1 : 0;
    }
    VF_CHECK(t, w.ok && told == 4);
    w.run(240);
    bool side[4] = {};
    for (const VfEntity id : wolves) {
        VF_CHECK(t, w.apart(id, hero) < 3);
        const f64 dx = w.at(id).x - w.at(hero).x, dz = w.at(id).z - w.at(hero).z;
        side[(dx > 0 ? 1 : 0) + (dz > 0 ? 2 : 0)] = true;
    }
    VF_CHECK(t, side[0] + side[1] + side[2] + side[3] >= 3);
}

void appears(Runner& t) {
    t.begin("creatures: appear where it is light or dark enough, up to their number, and go when far");
    World w;
    VfDay* day = day_of(w.e);
    const VfEntity hero = w.hero({0.5, 2, 0.5});
    const auto living = [&](const char* kind) {
        u32 n = 0;
        w.e.world.query_each(w.e.creatures.q_minds, [&](const VfEntity*, u32 count, void* const* columns) {
            for (u32 i = 0; i < count; ++i) {
                n += strings::get(static_cast<const VfMind*>(columns[0])[i].kind) == kind ? 1 : 0;
            }
        });
        return n;
    };
    w.run(900, true);
    VF_CHECK(t, w.ok && living("life:sheep") == 4 && living("life:bat") == 0);
    day->on = 1;
    day->daylight = 0; // nobody turns the clock here
    w.run(900, true);
    VF_CHECK(t, living("life:sheep") == 4 && living("life:bat") == 3);
    VF_CHECK(t, w.e.events.get(w.e.creatures.spawned)->sent_total == 7);
    w.get<VfTransform>(hero, w.e.entities.transform)->pos = {5000.5, 2, 5000.5};
    w.run(31, true);
    VF_CHECK(t, living("life:sheep") == 0 && living("life:bat") == 0);
}

void threads(Runner& t) {
    t.begin("creatures: the same on any number of threads");
    u64 hashes[2] = {};
    for (u32 k = 0; k < 2; ++k) {
        World w(k == 0 ? 1 : 4);
        (void)w.hero({0.5, 2, 0.5}, {1, 0, 0});
        for (u32 i = 0; i < 40; ++i) {
            const char* kinds[] = {"sheep", "wolf", "archer", "bat"};
            (void)w.spawn(kinds[i % 4],
                          {static_cast<f64>(i % 8) * 4 - 15.5, 2, static_cast<f64>(i / 8) * 5 - 10.5});
        }
        w.run(400, true);
        hashes[k] = w.e.world.hash();
    }
    VF_CHECK(t, hashes[0] == hashes[1]);
}

} // namespace

void run_creature_tests(Runner& t) {
    senses(t);
    behaves(t);
    packs(t);
    appears(t);
    threads(t);
}
