// Ways over the blocks and who walks them (engine/src/nav, app/walk).
#include "app/engine.h"
#include "nav/path.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace vf;
using nav::Found;
using nav::Kind;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    nav::Walker w;
    std::vector<nav::Point> path;
    u32 looked_at = 0;
    bool ok = false;

    explicit World(u32 threads = 1) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        const std::string packs[] = {"examples/content/nature"};
        ok = load_voxel_content(e, packs);
        for (i32 y = -1; y <= 0; ++y) {
            for (i32 z = -1; z <= 0; ++z) {
                for (i32 x = -1; x <= 0; ++x) {
                    e.voxels.world.create_chunk({x, y, z});
                }
            }
        }
        fill({{-32, -8, -32}, {31, -1, 31}}, "nature:stone");
    }
    void fill(IBox box, const char* state) {
        world::VoxelState s = 0;
        std::string error;
        ok = ok && e.voxels.registry.find_state(state, &s, &error);
        for (i32 y = box.min.y; y <= box.max.y; ++y) {
            for (i32 z = box.min.z; z <= box.max.z; ++z) {
                for (i32 x = box.min.x; x <= box.max.x; ++x) {
                    e.voxels.world.set({x, y, z}, world::kBlocks, s);
                }
            }
        }
    }
    world::Cells cells() { return {e.voxels.world, e.voxels.registry, e.voxels.blocks.collision()}; }
    Found find(VfDVec3 from, VfDVec3 to, u32 slice = nav::Search::kMaxNodes) {
        nav::Search s;
        s.start(w, from, to, 0.5f);
        Found f = Found::Searching;
        while (f == Found::Searching) {
            world::Cells c = cells();
            f = s.run(c, slice);
        }
        path = s.path();
        looked_at = s.looked_at();
        return f;
    }
    bool uses(Kind k) const {
        return std::ranges::any_of(path, [&](const nav::Point& p) { return p.kind == k; });
    }

    VfEntity walker(VfDVec3 pos, VfDVec3 goal, f32 speed = 4) {
        VfEntity id = 0;
        e.world.create(1, &id);
        const VfTransform t{pos, {}, 1};
        const VfVelocity v{};
        const VfBody b{0.6f, 1.8f, 0.6f, 24, 3, 0, 0};
        const VfWalk go{goal, speed, 0.5f, 1.1f, 3, 540, 1, 0, 0};
        const EntityRuntime& r = e.entities;
        e.world.set(id, *e.world.component(r.transform), &t);
        e.world.set(id, *e.world.component(r.velocity), &v);
        e.world.set(id, *e.world.component(r.body), &b);
        e.world.set(id, *e.world.component(r.walk), &go);
        return id;
    }
    template <class T> const T& get(VfEntity id, VfComponentId c) {
        return *static_cast<const T*>(e.world.get(id, *e.world.component(c)));
    }
    const VfDVec3& at(VfEntity id) { return get<VfTransform>(id, e.entities.transform).pos; }
    u32 state(VfEntity id) { return get<VfWalk>(id, e.entities.walk).state; }
    void aim(VfEntity id, VfDVec3 goal, u32 on = 1) {
        VfWalk go = get<VfWalk>(id, e.entities.walk);
        go.goal = goal;
        go.on = on;
        e.world.set(id, *e.world.component(e.entities.walk), &go);
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            ++e.tick;
            e.systems.run_phase(e, VF_PHASE_POST_TICK, e.tick, e.dt);
        }
    }
    int until(VfEntity id, u32 wanted, int most) { // ticks it took, -1: never
        for (int i = 0; i < most; ++i) {
            run(1);
            if (state(id) == wanted) {
                return i;
            }
        }
        return -1;
    }
};

void ways(Runner& t) {
    t.begin("nav: walls, jumps, drops, doors, ladders");
    World w;
    VF_CHECK(t, w.ok);
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Path && w.path.size() == 10);
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {8.5, 0, 8.5}) == Found::Path && w.path.size() == 8); // diagonal

    w.fill({{5, 0, -32}, {5, 1, 31}}, "nature:stone"); // a wall two high with a gap
    w.fill({{5, 0, 20}, {5, 1, 20}}, "core:air");
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Path);
    VF_CHECK(t, std::ranges::any_of(w.path, [](const nav::Point& p) { return p.cell == IVec3{5, 0, 20}; }));
    bool corner = false; // never diagonally past the edge of the wall
    for (usize i = 1; i < w.path.size(); ++i) {
        corner |= w.path[i - 1].cell.x != w.path[i].cell.x && w.path[i - 1].cell.z != w.path[i].cell.z &&
                  (w.path[i].cell.x == 5 || w.path[i - 1].cell.x == 5);
    }
    VF_CHECK(t, !corner);
    const usize whole = w.path.size();
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}, 7) == Found::Path && w.path.size() == whole);

    w.fill({{5, 0, 20}, {5, 1, 20}}, "nature:stone");
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Nearest);
    VF_CHECK(t, !w.path.empty() && w.path.back().cell.x == 4 && w.looked_at <= nav::Search::kMaxNodes);
    w.fill({{5, 1, 0}, {5, 1, 0}}, "core:air"); // one block high: a jump
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Path && w.uses(Kind::Jump) &&
                    w.uses(Kind::Drop));
    w.w.jump = 0;
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Nearest);
    w.w.jump = 1.1f;
    w.fill({{5, 0, 0}, {5, 0, 0}}, "nature:oak_fence"); // 1.5 high
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Nearest);
    w.fill({{5, 0, 0}, {5, 0, 0}}, "nature:oak_slab"); // half a block: no jump needed
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Path && !w.uses(Kind::Jump));

    World d;
    d.fill({{5, 0, -32}, {5, 2, 31}}, "nature:stone");
    d.fill({{5, 0, 0}, {5, 0, 0}}, "nature:oak_door[facing=east,half=lower,open=false]");
    d.fill({{5, 1, 0}, {5, 1, 0}}, "nature:oak_door[facing=east,half=upper,open=false]");
    VF_CHECK(t, d.ok);
    VF_CHECK(t, d.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Nearest);
    d.fill({{5, 0, 0}, {5, 0, 0}}, "nature:oak_door[facing=east,half=lower,open=true]");
    d.fill({{5, 1, 0}, {5, 1, 0}}, "nature:oak_door[facing=east,half=upper,open=true]");
    VF_CHECK(t, d.find({0.5, 0, 0.5}, {10.5, 0, 0.5}) == Found::Path);

    World l; // a plateau four high: a ladder up, and too deep to jump down
    l.fill({{10, 0, -32}, {31, 3, 31}}, "nature:stone");
    VF_CHECK(t, l.find({0.5, 0, 0.5}, {15.5, 4, 0.5}) != Found::Path);
    l.fill({{9, 0, 3}, {9, 3, 3}}, "nature:oak_ladder[facing=west]");
    VF_CHECK(t, l.ok && l.find({0.5, 0, 0.5}, {15.5, 4, 0.5}) == Found::Path && l.uses(Kind::Climb));
    l.w.drop = 1;
    VF_CHECK(t, l.find({15.5, 4, 0.5}, {0.5, 0, 0.5}) == Found::Path && l.uses(Kind::Climb));
    l.w.climb = false;
    VF_CHECK(t, l.find({0.5, 0, 0.5}, {15.5, 4, 0.5}) != Found::Path);

    VF_CHECK(t, w.find({0.5, 0, 0.5}, {500.5, 0, 0.5}) != Found::Path); // not loaded: no way
    VF_CHECK(t, w.find({NAN, 0, 0.5}, {5.5, 0, 0.5}) == Found::None);
    VF_CHECK(t, w.find({0.5, 0, 0.5}, {1e300, 0, 0.5}) == Found::None);
    VF_CHECK(t, w.find({0.5, 20, 0.5}, {5.5, 0, 0.5}) == Found::None); // far above the ground
}

void walkers(Runner& t) {
    t.begin("nav: walkers arrive, look again when the blocks change, give up for a while");
    World w;
    w.fill({{5, 0, -32}, {5, 1, 31}}, "nature:stone");
    w.fill({{5, 0, 10}, {5, 1, 10}}, "core:air");
    w.fill({{12, 0, -32}, {31, 0, 31}}, "nature:stone"); // up a block
    const VfEntity id = w.walker({0.5, 0, 0.5}, {20.5, 1, 0.5});
    const int took = w.until(id, VF_WALK_ARRIVED, 600);
    VF_CHECK(t, took > 150 && took < 350); // about 32 m at 4 m/s
    VF_CHECK(t, std::hypot(w.at(id).x - 20.5, w.at(id).z - 0.5) <= 0.6 && std::abs(w.at(id).y - 1) < 0.01);
    w.run(30);
    VF_CHECK(t, w.state(id) == VF_WALK_ARRIVED && std::hypot(w.at(id).x - 20.5, w.at(id).z - 0.5) <= 0.7);

    w.aim(id, {0.5, 0, 0.5}); // back; the gap closes while it is on the way, another one opens
    w.run(60);
    VF_CHECK(t, w.state(id) == VF_WALK_WALKING);
    w.fill({{5, 0, 10}, {5, 1, 10}}, "nature:stone");
    VF_CHECK(t, w.until(id, VF_WALK_NO_WAY, 600) >= 0);
    VF_CHECK(t, w.at(id).x > 5.9 && w.at(id).x < 7.5);
    w.fill({{5, 0, -9}, {5, 1, -9}}, "core:air");
    VF_CHECK(t, w.until(id, VF_WALK_ARRIVED, 900) >= 0);

    w.aim(id, {0.5, 0, 0.5}, 0);
    w.run(2);
    VF_CHECK(t, w.state(id) == VF_WALK_IDLE);
    const VfDVec3 rest = w.at(id);
    w.run(30);
    VF_CHECK(t, std::hypot(w.at(id).x - rest.x, w.at(id).z - rest.z) < 0.2);

    World l;
    l.fill({{10, 0, -32}, {31, 3, 31}}, "nature:stone");
    l.fill({{9, 0, 3}, {9, 3, 3}}, "nature:oak_ladder[facing=west]");
    const VfEntity up = l.walker({0.5, 0, 0.5}, {15.5, 4, 0.5});
    VF_CHECK(t, l.until(up, VF_WALK_ARRIVED, 900) >= 0 && std::abs(l.at(up).y - 4) < 0.01);
    l.aim(up, {0.5, 0, 0.5});
    VF_CHECK(t, l.until(up, VF_WALK_ARRIVED, 900) >= 0 && std::abs(l.at(up).y) < 0.01);
}

void crowd(Runner& t) {
    t.begin("nav: a crowd goes the same ways on 1 and on 4 threads");
    std::vector<VfDVec3> places[2];
    for (u32 run = 0; run < 2; ++run) {
        World w(run == 0 ? 1 : 4);
        w.fill({{0, 0, -32}, {0, 1, 31}}, "nature:stone");
        w.fill({{0, 0, -3}, {0, 1, -2}}, "core:air");
        std::vector<VfEntity> ids;
        for (int i = 0; i < 60; ++i) {
            ids.push_back(
                w.walker({-20.5 + i % 10, 0, -20.5 + i / 10 * 5}, {20.5 - i % 7, 0, 20.5 - i % 11}));
        }
        w.run(700);
        for (const VfEntity id : ids) {
            VF_CHECK(t, w.state(id) == VF_WALK_ARRIVED);
            places[run].push_back(w.at(id));
        }
        VF_CHECK(t, w.e.walk.searches >= 60 && w.e.walk.searches < 80);
        for (const VfEntity id : ids) {
            w.e.world.destroy(id);
        }
        w.run(1);
        VF_CHECK(t, w.e.walk.movers.empty() && w.e.walk.running.empty());
    }
    bool same = places[0].size() == places[1].size();
    for (usize i = 0; same && i < places[0].size(); ++i) {
        same = places[0][i].x == places[1][i].x && places[0][i].y == places[1][i].y &&
               places[0][i].z == places[1][i].z;
    }
    VF_CHECK(t, same);
}

} // namespace

void run_nav_tests(vf::test::Runner& t) {
    ways(t);
    walkers(t);
    crowd(t);
}
