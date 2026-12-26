// Bodies against blocks, rays, actions and modes (engine/src/physics, app/physics, app/input).
#include "app/engine.h"
#include "app/game_ui.h"
#include "app/physics.h"
#include "app/viewport.h"
#include "command/commands.h"
#include "core/strings.h"
#include "physics/body.h"
#include "render/renderer.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <yyjson.h>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    VfBody body{0.6f, 1.8f, 0.6f, 24.0f, 3.0f, 0, 0};
    f32 dt = 1.0f / 30.0f;

    World() {
        e.jobs.start(1);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        register_builtin_commands(e);
        const std::string packs[] = {"examples/content/nature"};
        ok = load_voxel_content(e, packs);
        for (i32 y = -1; y <= 0; ++y) { // 64 x 64 x 64 around the origin, a floor below y = 0
            for (i32 z = -1; z <= 0; ++z) {
                for (i32 x = -1; x <= 0; ++x) {
                    e.voxels.world.create_chunk({x, y, z});
                }
            }
        }
        fill({{-32, -1, -32}, {31, -1, 31}}, "nature:stone");
    }
    bool ok = false;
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
    void put(IVec3 p, const char* state) { fill({p, p}, state); }
    physics::Cells cells() { return {e.voxels.world, e.voxels.registry, e.voxels.blocks.collision()}; }
    // `walk`: wanted speed sideways, renewed every tick as a game does.
    void run(physics::Move* m, VfVec3 walk, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            m->vel.x = walk.x;
            m->vel.z = walk.z;
            physics::Cells c = cells();
            physics::move_body(c, body, dt, m);
        }
    }
    bool stuck(const physics::Move& m) {
        physics::Cells c = cells();
        return physics::overlaps(c, m.pos, body.width, body.height);
    }
};

physics::Move at(f64 x, f64 y, f64 z) {
    physics::Move m{};
    m.pos = {x, y, z};
    return m;
}

bool near(f64 a, f64 b, f64 eps = 1e-4) {
    return std::abs(a - b) < eps;
}

void bodies(Runner& t) {
    t.begin("physics: ground, walls, ceilings, a pit");
    World w;
    VF_CHECK(t, w.ok);
    physics::Move m = at(0.5, 5, 0.5);
    f32 hit = 0;
    for (int i = 0; i < 60; ++i) {
        w.run(&m, {}, 1);
        hit = std::max(hit, m.landed);
    }
    VF_CHECK(t, m.flags == VF_BODY_GROUND && m.pos.y == 0 && m.vel.y == 0 && m.landed == 0);
    VF_CHECK(t, std::abs(hit - std::sqrt(2.0f * 24 * 5)) < 1.0f); // the speed of a fall from 5 m

    w.fill({{4, 0, -5}, {4, 2, 5}}, "nature:stone"); // a wall at x = 4: slides along
    w.run(&m, {5, 0, 1}, 60);
    VF_CHECK(t, near(m.pos.x, 3.7) && near(m.pos.z, 2.5, 1e-3) && (m.flags & VF_BODY_WALL) != 0);
    VF_CHECK(t, m.vel.x == 0 && near(static_cast<f64>(m.vel.z), 1));

    m = at(0.5, 0, 0.5);
    w.run(&m, {}, 2);
    w.fill({{0, 2, 0}, {0, 2, 0}}, "nature:stone");
    m.vel.y = 8;
    w.run(&m, {}, 1);
    VF_CHECK(t, (m.flags & VF_BODY_CEILING) != 0 && near(m.pos.y, 0.2) && m.vel.y == 0);
    w.put({0, 2, 0}, "core:air");

    w.fill({{-12, -6, -4}, {-3, -2, 4}}, "nature:stone");
    w.fill({{-8, -4, 0}, {-7, -1, 0}}, "core:air"); // two blocks wide, four deep
    m = at(-3.5, 0, 0.5);
    w.run(&m, {}, 2);
    w.run(&m, {-4, 0, 0}, 90);
    VF_CHECK(t, near(m.pos.y, -4) && near(m.pos.x, -7.7) && !w.stuck(m)); // in it, at the far wall
    m.vel.y = 7.75f;
    w.run(&m, {4, 0, 0}, 60);
    VF_CHECK(t, near(m.pos.y, -4)); // no way out by a jump

    t.begin("physics: a jump is as high at any tick rate");
    for (const f32 tps : {20.0f, 30.0f, 60.0f, 144.0f}) {
        w.dt = 1 / tps;
        m = at(10.5, 0, 0.5);
        w.run(&m, {}, 2);
        m.vel.y = std::sqrt(2.0f * 24 * 1.25f);
        f64 top = 0;
        for (int i = 0; i < 200; ++i) {
            w.run(&m, {}, 1);
            top = std::max(top, m.pos.y);
        }
        VF_CHECK(t, top <= 1.2501 && top > 1.21 && m.pos.y == 0);
    }
    w.dt = 1.0f / 30;
}

void shapes(Runner& t) {
    t.begin("physics: slabs and stairs without a jump, a full block only with one");
    World w;
    w.put({3, 0, 0}, "nature:oak_slab");
    physics::Move m = at(0.5, 0, 0.5);
    w.run(&m, {}, 2);
    w.run(&m, {4, 0, 0}, 23);
    VF_CHECK(t, near(m.pos.y, 0.5) && m.pos.x > 3 && (m.flags & VF_BODY_GROUND) != 0);
    bool ground = true;
    for (int i = 0; i < 20; ++i) { // and down again, without flying
        w.run(&m, {4, 0, 0}, 1);
        ground = ground && (m.flags & VF_BODY_GROUND) != 0;
    }
    VF_CHECK(t, ground && m.pos.y == 0 && m.pos.x > 5);

    for (i32 i = 0; i < 5; ++i) {
        w.put({3 + i, i, 5}, "nature:oak_stairs[facing=east]");
        w.fill({{3 + i, i - 1, 5}, {3 + i, i - 1, 5}}, "nature:stone");
    }
    w.fill({{8, 4, 5}, {12, 4, 5}}, "nature:stone");
    m = at(1.5, 0, 5.5);
    w.run(&m, {}, 2);
    w.run(&m, {4, 0, 0}, 75);
    VF_CHECK(t, near(m.pos.y, 5) && m.pos.x > 9);

    w.put({3, 0, 10}, "nature:stone");
    m = at(0.5, 0, 10.5);
    w.run(&m, {}, 2);
    w.run(&m, {4, 0, 0}, 60);
    VF_CHECK(t, near(m.pos.x, 2.7) && m.pos.y == 0);
    m.vel.y = std::sqrt(2.0f * 24 * 1.25f);
    w.run(&m, {4, 0, 0}, 15);
    VF_CHECK(t, near(m.pos.y, 1) && m.pos.x > 3);

    t.begin("physics: fences, doors, ladders");
    w.fill({{3, 0, 14}, {3, 0, 16}}, "nature:oak_fence[north=true,south=true]");
    m = at(1.5, 0, 15.5);
    w.run(&m, {}, 2);
    for (int i = 0; i < 6; ++i) { // jumping at it does not help
        m.vel.y = std::sqrt(2.0f * 24 * 1.25f);
        w.run(&m, {4, 0, 0}, 25);
    }
    VF_CHECK(t, m.pos.x < 3.5 && !w.stuck(m));

    const auto door = [&](const char* open) {
        for (const char* half : {"lower", "upper"}) {
            const std::string s =
                std::string("nature:oak_door[facing=east,half=") + half + ",open=" + open + "]";
            w.put({-4, half[0] == 'l' ? 0 : 1, 20}, s.c_str());
        }
    };
    w.fill({{-4, 0, 18}, {-4, 2, 22}}, "nature:stone");
    w.put({-4, 1, 20}, "core:air");
    door("false");
    m = at(-7.5, 0, 20.5);
    w.run(&m, {}, 2);
    w.run(&m, {4, 0, 0}, 60);
    VF_CHECK(t, m.pos.x < -3.5 && (m.flags & VF_BODY_WALL) != 0);
    door("true");
    w.run(&m, {4, 0, 0}, 60);
    VF_CHECK(t, m.pos.x > -2);
    m = at(-3.9, 0, 20.5); // whoever a door closes on walks out
    door("false");
    VF_CHECK(t, w.stuck(m));
    w.run(&m, {}, 2);
    w.run(&m, {-4, 0, 0}, 30);
    VF_CHECK(t, m.pos.x < -5 && m.pos.y == 0);

    w.fill({{-10, 0, 9}, {-10, 5, 9}}, "nature:stone");
    w.fill({{-10, 0, 10}, {-10, 5, 10}}, "nature:oak_ladder[facing=south]");
    m = at(-9.5, 4, 10.5);
    w.run(&m, {}, 10);
    VF_CHECK(t, (m.flags & VF_BODY_CLIMB) != 0 && m.pos.y > 2.9 && m.pos.y < 4.01); // sinks slowly at most
    m.vel.y = 3;
    w.run(&m, {}, 20);
    VF_CHECK(t, m.pos.y > 4.5);
    w.body.climb = 0;
    w.run(&m, {}, 60);
    VF_CHECK(t, m.pos.y == 0);

    t.begin("physics: a careful body stays on the edge, but walks down a step");
    w.body = {0.6f, 1.8f, 0.6f, 24, 3, 0, 0};
    w.fill({{-24, 0, -24}, {-20, 1, -20}}, "nature:stone");
    m = at(-22, 2, -22);
    w.run(&m, {}, 2);
    for (const VfVec3 dir : {VfVec3{3, 0, 0}, VfVec3{3, 0, 3}, VfVec3{-3, 0, 1}, VfVec3{0, 0, -3}}) {
        m.flags |= VF_BODY_CAREFUL;
        w.run(&m, dir, 60);
        VF_CHECK(t, m.pos.y == 2 && (m.flags & VF_BODY_GROUND) != 0 && (m.flags & VF_BODY_CAREFUL) != 0);
    }
    VF_CHECK(t, m.pos.z < -24 && m.pos.z > -24.31); // as far out as the feet still hold
    m.flags &= ~VF_BODY_CAREFUL;
    w.run(&m, {0, 0, -3}, 40);
    VF_CHECK(t, m.pos.y == 0);
    w.fill({{-24, 0, -15}, {-22, 0, -15}}, "nature:oak_slab");
    m = at(-23, 0.5, -14.5);
    w.run(&m, {}, 2);
    m.flags |= VF_BODY_CAREFUL;
    w.run(&m, {0, 0, 3}, 30);
    VF_CHECK(t, m.pos.y == 0 && m.pos.z > -12);

    t.begin("physics: a chunk that is not loaded holds");
    m = at(100.5, 10, 0.5);
    m.vel = {1, -5, 0};
    w.body = {0.6f, 1.8f, 0.6f, 24, 3, 0, 0};
    w.run(&m, {1, 0, 0}, 30);
    VF_CHECK(t, m.flags == VF_BODY_WAITING && m.pos.x == 100.5 && m.pos.y == 10);
    m = at(28, 0, 0.5);
    w.run(&m, {4, 0, 0}, 60);
    VF_CHECK(t, near(m.pos.x, 31.7)); // the edge of the loaded world is a wall
}

void never_stuck(Runner& t) {
    t.begin("physics: nobody gets into a block, whatever the way");
    World w;
    u64 seed = 11;
    const auto next = [&] {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<u32>(seed >> 33);
    };
    const char* kinds[] = {"nature:stone",
                           "nature:oak_slab",
                           "nature:oak_slab[half=top]",
                           "nature:oak_fence[east=true,north=true]",
                           "nature:oak_stairs[facing=west]",
                           "nature:oak_door[facing=north]",
                           "nature:oak_trapdoor[open=true]",
                           "nature:oak_ladder[facing=east]"};
    for (int i = 0; i < 700; ++i) {
        w.put({static_cast<i32>(next() % 16) - 8, static_cast<i32>(next() % 8),
               static_cast<i32>(next() % 16) - 8},
              kinds[next() % std::size(kinds)]);
    }
    int walks = 0;
    bool free = true, inside = true;
    f64 way = 0;
    for (int k = 0; walks < 60 && k < 4000; ++k) {
        physics::Move m = at(static_cast<f64>(next() % 1600) / 100 - 8, static_cast<f64>(next() % 800) / 100,
                             static_cast<f64>(next() % 1600) / 100 - 8);
        if (w.stuck(m)) {
            continue;
        }
        ++walks;
        VfVec3 dir{};
        for (int i = 0; i < 200; ++i) {
            if (i % 20 == 0) {
                dir = {static_cast<f32>(next() % 17) - 8, 0, static_cast<f32>(next() % 17) - 8};
            }
            if (next() % 10 == 0) {
                m.vel.y = static_cast<f32>(next() % 12);
            }
            const VfDVec3 was = m.pos;
            w.run(&m, dir, 1);
            way += std::abs(m.pos.x - was.x);
            free = free && !w.stuck(m);
            inside = inside && m.pos.y >= 0;
        }
    }
    VF_CHECK(t, walks == 60 && free && inside && way > 300);
}

void rays(Runner& t) {
    t.begin("physics: rays see shapes and bodies");
    World w;
    w.put({3, 0, 0}, "nature:oak_slab");
    w.put({5, 0, 0}, "nature:stone");
    VfRayQuery q{{0.5, 0.75, 0.5}, {2, 0, 0}, 10, 0, VF_RAY_BLOCKS | VF_RAY_ENTITIES, 0};
    VfRayHit h;
    VF_CHECK(t, cast_ray(w.e, q, &h) && h.voxel.x == 5 && h.face == 1 &&
                    near(static_cast<f64>(h.distance), 4.5));
    q.origin.y = 0.25;
    VF_CHECK(t, cast_ray(w.e, q, &h) && h.voxel.x == 3 && near(static_cast<f64>(h.distance), 2.5));
    q.max = 2;
    VF_CHECK(t, !cast_ray(w.e, q, &h) && h.kind == VF_RAY_HIT_NONE);
    q.origin = {3.5, 2, 0.5};
    q.dir = {0, -1, 0};
    VF_CHECK(t, cast_ray(w.e, q, &h) && h.face == 2 && near(static_cast<f64>(h.distance), 1.5));

    VfEntity ids[2] = {};
    w.e.world.create(2, ids);
    for (int i = 0; i < 2; ++i) {
        const VfTransform at{{1.5 + i, 0, 0.5}, {}, 1};
        w.e.world.set(ids[i], *w.e.world.component(w.e.entities.transform), &at);
        w.e.world.set(ids[i], *w.e.world.component(w.e.entities.body), &w.body);
    }
    index_entities(w.e);
    q = {{0.5, 0.25, 0.5}, {1, 0, 0}, 10, 0, VF_RAY_BLOCKS | VF_RAY_ENTITIES, 0};
    VF_CHECK(t, cast_ray(w.e, q, &h) && h.entity == ids[0] && near(static_cast<f64>(h.distance), 0.7));
    q.ignore = ids[0];
    VF_CHECK(t, cast_ray(w.e, q, &h) && h.entity == ids[1] && h.kind == VF_RAY_HIT_ENTITY);
    q.flags = VF_RAY_BLOCKS;
    VF_CHECK(t, cast_ray(w.e, q, &h) && h.kind == VF_RAY_HIT_BLOCK && h.voxel.x == 3);
}

VfStr str(const char* s) {
    return VfStr{s, std::string_view(s).size()};
}

bool action(InputRuntime& in, const char* name, const char* key, const char* mode, const char* command = "",
            const char* args = "", u32 kind = VF_ACTION_BUTTON) {
    const VfStr keys[] = {str(key)}, modes[] = {str(mode)};
    VfActionDesc d{};
    d.struct_size = sizeof(d);
    d.name = str(name);
    d.kind = kind;
    d.keys = keys;
    d.key_count = 1;
    d.modes = modes;
    d.mode_count = mode[0] ? 1 : 0;
    d.command = str(command);
    d.command_args_json = str(args);
    std::string error;
    return in.add_action(d, &error);
}

bool declare(InputRuntime& in, bool all = true) {
    in.begin_registration();
    bool ok = true;
    std::string error;
    for (const auto& [name, flags] :
         {std::pair{"t:play", VF_MODE_CAPTURE_MOUSE}, {"t:pause", VF_MODE_PAUSE}}) {
        VfModeDesc m{sizeof(VfModeDesc), str(name), flags, {}};
        ok = ok && in.define_mode(m, &error);
    }
    ok = ok && action(in, "t:jump", "Space", "t:play") &&
         action(in, "t:menu", "Escape", "t:play", "mode.push", R"({"mode":"t:pause"})") &&
         action(in, "t:back", "Escape", "t:pause", "mode.pop") &&
         action(in, "t:look", "MouseMove", "t:play", "", "", VF_ACTION_MOTION);
    if (all) {
        ok = ok && action(in, "t:gone", "G", "");
    }
    in.end_registration();
    return ok;
}

bool call(VfEngine& e, const char* command, const std::string& json) {
    yyjson_doc* doc = yyjson_read(json.data(), json.size(), 0);
    JsonWriter out;
    std::string error;
    const VfResult r =
        execute_command(e, "test", command, doc ? yyjson_doc_get_root(doc) : nullptr, out, &error);
    yyjson_doc_free(doc);
    return r == VF_OK;
}

// The camera of view.world {follow}: hands instead of the own model, never inside a block.
void camera(Runner& t) {
    t.begin("camera: first person shows the hands and what they hold, third person the hero");
    World w;
    VfEngine& e = w.e;
    const EntityRuntime& r = e.entities;
    std::string error;
    for (const char* name : {"t:hero", "t:hands", "t:item"}) {
        model::Model m = model::Model::make_default(name);
        m.parts[0].volume.fill_box({{-2, 0, -2}, {1, 3, 1}}, 1);
        VF_CHECK(t, e.entities.models.add(name, std::move(m), nullptr, &error));
    }
    VfEntity ids[4] = {}; // hero, hands, an item in the hands, an item of the hero
    e.world.create(4, ids);
    const auto set = [&](VfEntity id, VfComponentId c, const void* v) {
        e.world.set(id, *e.world.component(c), v);
    };
    const char* models[4] = {"t:hero", "t:hands", "t:item", "t:item"};
    for (int i = 0; i < 4; ++i) {
        const VfModelRef m{strings::intern(models[i])};
        set(ids[i], r.model, &m);
    }
    VfTransform at{{0.5, 0, 0.5}, {}, 1};
    VfLook look{0, 0, 1.6f};
    set(ids[0], r.transform, &at);
    set(ids[0], r.look, &look);
    set(ids[0], r.body, &w.body);
    const VfViewModel of{ids[0]};
    set(ids[1], r.view_model, &of);
    for (int i = 0; i < 2; ++i) {
        VfAttach a{};
        a.to = ids[1 - i];
        a.scale = 1;
        set(ids[2 + i], r.attach, &a);
    }
    const auto follow = [&](const char* more) {
        return call(e, "view.world", "{\"show\":true,\"follow\":" + std::to_string(ids[0]) + more + "}");
    };
    const u32 first = e.entities.models.find(strings::intern("t:hero"))->first_part;
    const auto shown = [&] {
        u32 seen = 0; // bits: hero, hands, item
        for (const render::EntityPart& p : viewport_scene(e).entities.parts) {
            seen += 1u << ((p.source - first) * 4);
        }
        return seen;
    };
    VF_CHECK(t, follow(R"(,"distance":4,"fov":70)"));
    VF_CHECK(t, shown() == 0x101 && std::abs(e.view.camera.fov_y - 1.2217f) < 1e-3f);
    VF_CHECK(t, follow(R"(,"distance":0)") && shown() == 0x110);
    const render::Vec3 eye = e.view.camera.eye();
    VF_CHECK(t, std::abs(eye.y - 1.6f) < 1e-4f && std::abs(eye.z - 0.5f) < 1e-4f);

    t.begin("camera: a shake turns the picture, not the aim, and ends");
    const auto tick = [&] {
        viewport_follow_tick(e);
        ++e.tick;
    };
    e.dt = w.dt;
    VfShake shake{1};
    set(ids[0], r.shake, &shake);
    tick();
    e.view.tick_part = 1;
    bool turned = false;
    for (int i = 0; i < 10; ++i) {
        (void)viewport_scene(e);
        const f32 off = std::abs(std::remainder(e.view.eye_yaw - look.yaw, 360.0f));
        turned = turned || off > 0.1f;
        VF_CHECK(t, off <= 2.3f && std::abs(e.view.eye_pitch - look.pitch) <= 2.3f);
        tick();
    }
    const auto* aim = static_cast<const VfLook*>(e.world.get(ids[0], *e.world.component(r.look)));
    VF_CHECK(t, turned && aim && aim->yaw == look.yaw && aim->pitch == look.pitch);
    shake.amount = 0;
    set(ids[0], r.shake, &shake);
    tick();
    (void)viewport_scene(e);
    VF_CHECK(t, e.view.eye_yaw == look.yaw && e.view.eye_pitch == look.pitch);

    t.begin("camera: a wall, a corner and a low ceiling bring it nearer");
    VF_CHECK(t, follow(R"(,"distance":4)"));
    w.fill({{-3, 0, -2}, {3, 4, -2}}, "nature:stone"); // behind the back
    w.fill({{-2, 0, -3}, {-2, 4, 3}}, "nature:stone");
    w.fill({{-3, 3, -3}, {3, 3, 3}}, "nature:stone");
    bool outside = true;
    f32 nearest = 100;
    for (int yaw = 0; yaw < 360; yaw += 5) {
        for (int pitch = -85; pitch <= 85; pitch += 10) {
            look = {static_cast<f32>(yaw), static_cast<f32>(pitch), 1.6f};
            set(ids[0], r.look, &look);
            e.view.follow_before = look;
            (void)viewport_scene(e);
            const render::Vec3 c = e.view.camera.eye();
            const VfDVec3 low{static_cast<f64>(c.x), static_cast<f64>(c.y) - 0.06, static_cast<f64>(c.z)};
            physics::Cells cells = w.cells();
            outside = outside && !physics::overlaps(cells, low, 0.12f, 0.12f);
            nearest = std::min(nearest, e.view.camera.distance);
        }
    }
    VF_CHECK(t, outside && nearest < 2);
    VF_CHECK(t,
             call(e, "view.world", R"({"follow":false})") && std::abs(e.view.camera.fov_y - 0.698f) < 1e-3f);
}

void gamepad(Runner& t) {
    t.begin("input: a gamepad has buttons and a motion of its own");
    World w;
    VfEngine& e = w.e;
    InputRuntime& in = e.input;
    VF_CHECK(t, declare(in) && call(e, "mode.push", R"({"mode":"t:play"})"));
    VF_CHECK(t, call(e, "input.bind", R"({"action":"t:jump","keys":["Space","PadA"]})") &&
                    call(e, "input.bind", R"({"action":"t:look","keys":["MouseMove","PadLook"]})"));
    VF_CHECK(t, !call(e, "input.bind", R"({"action":"t:jump","keys":["PadLook"]})") &&
                    !call(e, "input.bind", R"({"action":"t:look","keys":["PadA"]})"));
    platform::WindowEvents pad;
    pad.pressed.add(platform::kButtonPadA);
    pad.held.add(platform::kButtonPadA);
    pad.look_dx = 5;
    pad.mouse_dx = 2;
    pad.pad_used = true;
    (void)feed_window(e, pad);
    in.publish();
    VF_CHECK(t, in.find("t:jump")->flags == (VF_ACTION_DOWN | VF_ACTION_PRESSED) && in.states()[3].x == 7);
    // Hints name what is in the hands of the player.
    VF_CHECK(t, keys_text(in, "t:jump").find('A') == std::string::npos);
    (void)feed_game_ui(e, pad);
    VF_CHECK(t, in.pad && keys_text(in, "t:jump") == "A");
    (void)feed_game_ui(e, {});
    VF_CHECK(t, in.pad); // put down for a moment
    platform::WindowEvents mouse;
    mouse.mouse_dx = 1;
    (void)feed_game_ui(e, mouse);
    VF_CHECK(t, !in.pad);
    // A new key does not take the button of the gamepad away, and the other way round.
    using platform::Button;
    const Button f = platform::button_from_name("F"), b = platform::button_from_name("PadB");
    const std::vector<Button> had = in.find("t:jump")->keys;
    VF_CHECK(t, keys_with(had, f) == (std::vector<Button>{f, platform::kButtonPadA}));
    VF_CHECK(t, keys_with(had, b) == (std::vector<Button>{b, had[0]}));
    for (Button x = 1; x < platform::kButtonCount; ++x) {
        VF_CHECK(t, platform::button_from_name(platform::button_name(x)) == x);
    }
}

void input(Runner& t) {
    t.begin("input: keys and commands feed the same actions, a menu takes them");
    using platform::Key;
    World w;
    VfEngine& e = w.e;
    InputRuntime& in = e.input;
    VF_CHECK(t, declare(in) && in.actions().size() == 5);
    VF_CHECK(t, !action(in, "t:bad", "NoSuchKey", "") && !action(in, "t:bad", "W", "t:nowhere") &&
                    !action(in, "t:bad", "MouseMove", "") && !action(in, "Bad", "W", ""));
    const auto flags = [&](const char* name) { return in.find(name)->flags; };
    const auto key = [](Key k) { return static_cast<platform::Button>(k); };
    platform::WindowEvents tap, none;
    tap.pressed.add(key(Key::Space));
    VF_CHECK(t, !call(e, "input.action", R"({"action":"t:jump"})")); // no mode hears it
    VF_CHECK(t, call(e, "mode.switch", R"({"mode":"t:play"})") && in.captures_mouse());

    feed_window(e, tap); // shorter than a tick: not lost
    feed_window(e, none);
    in.publish();
    VF_CHECK(t, flags("t:jump") == (VF_ACTION_DOWN | VF_ACTION_PRESSED));
    in.publish();
    VF_CHECK(t, flags("t:jump") == VF_ACTION_RELEASED);
    in.publish();
    VF_CHECK(t, flags("t:jump") == 0);

    VF_CHECK(t, call(e, "input.action", R"({"action":"t:jump","hold":true})"));
    in.publish();
    in.publish();
    VF_CHECK(t, flags("t:jump") == VF_ACTION_DOWN);
    platform::WindowEvents escape;
    escape.pressed.add(key(Key::Escape));
    escape.held.add(key(Key::Escape));
    escape.mouse_dx = 5;
    VF_CHECK(t, feed_window(e, escape)); // one press opens the menu and does not close it at once
    VF_CHECK(t, in.stack().size() == 2 && in.paused() && !in.captures_mouse());
    in.publish();
    VF_CHECK(t, flags("t:jump") == VF_ACTION_RELEASED && !in.heard(*in.find("t:jump")));
    feed_window(e, escape);
    VF_CHECK(t, in.stack().size() == 1 && !in.paused());
    in.publish();
    VF_CHECK(t, (flags("t:jump") & VF_ACTION_DOWN) != 0 && (flags("t:jump") & VF_ACTION_PRESSED) == 0);
    VF_CHECK(t, call(e, "input.action", R"({"action":"t:jump","hold":false})"));
    platform::WindowEvents mouse;
    mouse.mouse_dx = 3;
    mouse.mouse_dy = -2;
    in.publish();
    feed_window(e, mouse);
    feed_window(e, mouse);
    VF_CHECK(t, call(e, "input.action", R"({"action":"t:look","motion":[10,0]})"));
    in.publish();
    VF_CHECK(t, in.states()[3].x == 16 && in.states()[3].y == -4);
    in.publish();
    VF_CHECK(t, in.states()[3].x == 0);

    t.begin("input: the player's keys, hot reload");
    VF_CHECK(t, call(e, "input.bind", R"({"action":"t:jump","keys":["j","MouseLeft"]})"));
    VF_CHECK(t, !call(e, "input.bind", R"({"action":"t:jump","keys":["MouseMove"]})"));
    feed_window(e, tap);
    in.publish();
    VF_CHECK(t, flags("t:jump") == 0);
    const std::string text = in.to_toml();
    VF_CHECK(t, text.find("\"t:jump\" = [\"J\", \"MouseLeft\"]") != std::string::npos);
    VF_CHECK(t, declare(in, false) && in.actions().size() == 4 && in.find("t:jump")->keys.size() == 2 &&
                    in.stack().size() == 1 && in.states().size() == 4);
    VF_CHECK(t, call(e, "input.bind", R"({"action":"t:jump"})") && in.find("t:jump")->keys.size() == 1);
    std::vector<std::string> warnings;
    in.load_toml(text + "\"t:nothing\" = []\n\"t:back\" = [\"Nokey\"]\n", "keys.toml", &warnings);
    VF_CHECK(t, in.find("t:jump")->keys.size() == 2 && warnings.size() == 2);
}

} // namespace

void run_physics_tests(vf::test::Runner& t) {
    bodies(t);
    shapes(t);
    never_stuck(t);
    rays(t);
    camera(t);
    input(t);
    gamepad(t);
}
