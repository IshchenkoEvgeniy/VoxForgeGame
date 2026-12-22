// Entities in the world: search, numbers, sleep, clips, held items (engine/src/entity, app/entities).
#include "api/engine_api.h"
#include "app/engine.h"
#include "core/strings.h"
#include "render/renderer.h"
#include "test.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;

    explicit World(u32 threads = 1) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
    }
    void tick() { // run_tick without what belongs to the main loop
        e.events.begin_tick(++e.tick);
        begin_entity_tick(e);
        e.systems.run_phase(e, VF_PHASE_POST_TICK, e.tick, e.dt);
    }
    const ecs::ComponentEntry& c(VfComponentId id) { return *e.world.component(id); }
    VfEntity spawn(VfDVec3 pos) {
        VfEntity id = 0;
        const VfTransform t{pos, {}, 1};
        e.world.create(1, &id);
        e.world.set(id, c(e.entities.transform), &t);
        return id;
    }
    template <class T> void set(VfEntity id, VfComponentId comp, const T& v) { e.world.set(id, c(comp), &v); }
    template <class T> const T* get(VfEntity id, VfComponentId comp) {
        return static_cast<const T*>(e.world.get(id, c(comp)));
    }
    void persistent(VfEntity id) { set(id, e.entities.persistent, VfPersistent{0}); }
};

u64 next(u64& s) {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return s >> 33;
}

void search(Runner& t) {
    t.begin("entity: search finds what looking at everything finds");
    entity::SpatialIndex index;
    u64 seed = 7;
    std::vector<entity::SpatialIndex::Item> all;
    const auto coord = [&](i32 span) {
        return static_cast<f64>(static_cast<i64>(next(seed) % static_cast<u64>(span * 200)) - span * 100) /
               100.0;
    };
    for (u64 i = 1; i <= 3000; ++i) {
        all.push_back({{coord(150), coord(40), coord(150)}, i});
        index.add(i, all.back().pos);
    }
    index.add(9999, {std::nan(""), 0, 0}); // left out
    index.add(9998, {1e300, 0, 0});
    index.build();
    bool same = true;
    for (int k = 0; k < 200; ++k) {
        const VfNearQuery q{{coord(170), coord(50), coord(170)},
                            static_cast<f32>(next(seed) % 90),
                            1 + static_cast<u32>(next(seed) % 40)};
        const auto even = [](VfEntity id) { return id % 2 == 0; };
        std::vector<VfNearHit> want;
        for (const auto& it : all) {
            const f64 x = it.pos.x - q.center.x, y = it.pos.y - q.center.y, z = it.pos.z - q.center.z;
            const f64 d2 = x * x + y * y + z * z;
            if (even(it.entity) && d2 <= static_cast<f64>(q.radius) * static_cast<f64>(q.radius)) {
                want.push_back({it.entity, static_cast<f32>(std::sqrt(d2)), 0});
            }
        }
        std::sort(want.begin(), want.end(), [](const VfNearHit& a, const VfNearHit& b) {
            return a.distance != b.distance ? a.distance < b.distance : a.entity < b.entity;
        });
        want.resize(std::min<usize>(want.size(), q.max));
        std::vector<VfNearHit> got(q.max);
        got.resize(index.near(q, got.data(), even));
        same = same && got.size() == want.size() &&
               std::equal(got.begin(), got.end(), want.begin(), [](const VfNearHit& a, const VfNearHit& b) {
                   return a.entity == b.entity && a.distance == b.distance;
               });
    }
    VF_CHECK(t, same);

    t.begin("entity: search through the API");
    World w;
    const VfEntity a = w.spawn({1, 0, 0}), b = w.spawn({3, 0, 0});
    w.persistent(b);
    begin_entity_tick(w.e);
    VfSystemCtx ctx;
    ctx.engine = &w.e;
    ctx.cmds = &w.e.command_buffer;
    const VfNearQuery q[2] = {{{0, 0, 0}, 10, 4}, {{100, 0, 0}, 10, 4}};
    VfNearHit hits[8];
    u32 counts[2];
    const VfEngineApi& api = *api::engine_api();
    VF_CHECK(t, api.entities_near(&ctx, q, 2, nullptr, 0, hits, 8, counts) == VF_OK);
    VF_CHECK(t, counts[0] == 2 && counts[1] == 0 && hits[0].entity == a && hits[1].entity == b);
    VF_CHECK(t, api.entities_near(&ctx, q, 1, &w.e.entities.persistent, 1, hits, 8, counts) == VF_OK &&
                    counts[0] == 1 && hits[0].entity == b);
    VF_CHECK(t, api.entities_near(&ctx, q, 2, nullptr, 0, hits, 7, counts) == VF_ERR_BUFFER_TOO_SMALL);
    const VfNearQuery bad{{0, 0, 0}, 1000, 1};
    VF_CHECK(t, api.entities_near(&ctx, &bad, 1, nullptr, 0, hits, 8, counts) == VF_ERR_INVALID_ARG);
    const u64 numbers[2] = {1, 77};
    VfEntity found[2];
    VF_CHECK(t, api.entities_by_number(&ctx, numbers, 2, found) == VF_OK && found[0] == b && found[1] == 0);
}

void numbers(Runner& t) {
    t.begin("entity: numbers are given once and never twice");
    World w;
    const VfEntity a = w.spawn({}), b = w.spawn({});
    w.persistent(a);
    w.persistent(b);
    index_entities(w.e); // a query gives none
    VF_CHECK(t, w.get<VfPersistent>(a, w.e.entities.persistent)->number == 0);
    begin_entity_tick(w.e);
    VF_CHECK(t, w.get<VfPersistent>(a, w.e.entities.persistent)->number == 1);
    VF_CHECK(t, entity_by_number(w.e, 2) == b);
    w.e.world.destroy(b);
    VF_CHECK(t, entity_by_number(w.e, 2) == 0);
    const VfEntity c = w.spawn({}), d = w.spawn({});
    w.persistent(c);
    w.set(d, w.e.entities.persistent, VfPersistent{50}); // from a save
    begin_entity_tick(w.e);
    begin_entity_tick(w.e);
    VF_CHECK(t, entity_by_number(w.e, 51) == c && entity_by_number(w.e, 50) == d);
}

void sleeping(Runner& t) {
    t.begin("entity: sleep and waking with the chunk");
    World w;
    worldgen::Terrain flat;
    VoxelRuntime& v = w.e.voxels;
    v.streamer.set_generator(&flat, 1, w.e.jobs);
    std::string error;
    VF_CHECK(t, v.streamer.set_source({"far", {100000, 0, 0}, 0, 0}, &error)); // only that sleep is on
    const world::ChunkHandle here = v.world.create_chunk({0, 0, 0});
    const VfEntity keeper = w.spawn({5, 1, 5}), held = w.spawn({5, 1, 5}), arrow = w.spawn({6, 1, 5}),
                   hero = w.spawn({7, 1, 5}), sword = w.spawn({7, 1, 5}), lost = w.spawn({200, 1, 5});
    w.persistent(keeper);
    w.persistent(held);
    w.persistent(lost);
    w.set(held, w.e.entities.attach, VfAttach{keeper, 0, {}, {}, 1});
    w.e.world.set(hero, w.c(w.e.entities.awake), nullptr);
    w.set(sword, w.e.entities.attach, VfAttach{hero, 0, {}, {}, 1});
    begin_entity_tick(w.e);
    VF_CHECK(t, w.e.world.alive(keeper) && w.e.world.alive(arrow) && !w.e.world.alive(lost));
    VF_CHECK(t, w.e.entities.sleep.count() == 1); // spawned where nothing is loaded: waits there

    const u64 before = w.e.entities.sleep.hash(0);
    v.world.remove_chunk(here);
    begin_entity_tick(w.e);
    VF_CHECK(t, !w.e.world.alive(keeper) && !w.e.world.alive(held) && !w.e.world.alive(arrow));
    VF_CHECK(t, w.e.world.alive(hero) && w.e.world.alive(sword)); // what the hero holds stays
    VF_CHECK(t, w.e.entities.sleep.count() == 3 && w.e.entities.gone_total == 1);
    VF_CHECK(t, w.e.entities.sleep.hash(0) != before);

    (void)v.world.create_chunk({0, 0, 0});
    begin_entity_tick(w.e);
    const VfEntity k = entity_by_number(w.e, 1), h = entity_by_number(w.e, 2);
    VF_CHECK(t, k != 0 && h != 0 && w.e.entities.sleep.count() == 1);
    VF_CHECK(t, h != 0 && w.get<VfAttach>(h, w.e.entities.attach)->to == k); // still in the same hand
    VF_CHECK(t, k != 0 && w.get<VfTransform>(k, w.e.entities.transform)->pos.x == 5);

    t.begin("entity: a component that changed while its owner slept");
    struct Old {
        u32 a;
    };
    struct New {
        f32 fresh;
        u32 a;
    };
    const auto name = [](const char* s) { return VfStr{s, std::char_traits<char>::length(s)}; };
    VfFieldDesc a_field{};
    a_field.name = name("a"), a_field.type = VF_FIELD_U32, a_field.array_len = 1;
    VfTypeDesc type{};
    type.struct_size = sizeof(type), type.name = name("t:thing"), type.version = 1, type.size = 4,
    type.align = 4;
    type.fields = &a_field, type.field_count = 1;
    VfComponentId thing = 0;
    VF_CHECK(t, w.e.world.register_component(type, &thing, &error) == VF_OK);
    w.set(k, thing, Old{42});
    v.world.remove_chunk(v.world.find_chunk({0, 0, 0}));
    begin_entity_tick(w.e);
    VfFieldDesc now[2] = {a_field, a_field};
    now[0].name = name("fresh"), now[0].type = VF_FIELD_F32;
    now[1].offset = 4;
    type.fields = now, type.field_count = 2, type.size = 8;
    VF_CHECK(t, w.e.world.register_component(type, &thing, &error) == VF_OK);
    (void)v.world.create_chunk({0, 0, 0});
    begin_entity_tick(w.e);
    const VfEntity again = entity_by_number(w.e, 1);
    VF_CHECK(t, again != 0 && w.get<New>(again, thing)->a == 42);
}

model::Model walker() {
    model::Model m = model::Model::make_default("walker");
    m.parts[0].volume.fill_box({{-1, 0, -1}, {0, 3, 0}}, 1);
    model::Bone b;
    b.id = m.rig.next_bone_id++;
    b.name = "arm";
    b.head = {0, 0, 0};
    b.tail = {0, 16, 0};
    m.rig.bones.push_back(b);
    m.parts[0].bone = b.id;
    const auto clip = [&](const char* name, model::Loop loop, f32 degrees) {
        model::Clip c;
        c.id = m.rig.next_clip_id++;
        c.name = name;
        c.fps = 10;
        c.length = 10; // a second
        c.loop = loop;
        model::Key k;
        k.value = {degrees, 0, 0};
        c.set_key(b.id, model::Channel::Rotation, k);
        c.events = {{0, "start"}, {5, "step"}, {10, "end"}};
        m.rig.clips.push_back(c);
    };
    clip("walk", model::Loop::Loop, 0);
    clip("hit", model::Loop::Once, 90);
    clip("sway", model::Loop::PingPong, 0);
    return m;
}

std::string play(const entity::EntityModel& m, VfAnim& a, const char* clip, int ticks, f32 dt) {
    std::string got;
    a.clip = strings::intern(clip);
    for (int i = 0; i < ticks; ++i) {
        entity::advance(a, &m, dt, [&](VfStringId name) {
            got += strings::get(name);
            got += std::to_string(i) + " ";
        });
    }
    return got;
}

void clips(Runner& t) {
    t.begin("entity: clip events come once each time round");
    entity::ModelLibrary lib;
    std::string error;
    VF_CHECK(t, lib.add("t:walker", walker(), nullptr, &error));
    VF_CHECK(t, !lib.add("t:walker", walker(), nullptr, &error));
    const entity::EntityModel& m = *lib.find(strings::intern("t:walker"));
    const VfAnim fresh{0, 1, 0.5f, 0, 0, 0, 0, 0, 1, 0};
    VfAnim a = fresh;
    // A quarter of a second per tick: 0..0.25, ..0.5, ..0.75, ..1.0 = round.
    VF_CHECK(t, play(m, a, "walk", 8, 0.25f) == "start0 end0 step1 start3 end3 step5 start7 end7 ");
    VF_CHECK(t, a.blend == 1); // the first clip does not fade in
    a = fresh;
    VF_CHECK(t, play(m, a, "hit", 8, 0.25f) == "start0 step1 end3 " && a.finished == 1 && a.time == 1);
    a.restart = 1;
    VF_CHECK(t, play(m, a, "hit", 2, 0.25f) == "start0 step1 " && a.finished == 0 && a.restart == 0);
    a = fresh;
    VF_CHECK(t, play(m, a, "sway", 8, 0.25f) == "start0 step1 end3 step5 start7 ");
    a = fresh;
    a.speed = 0;
    VF_CHECK(t, play(m, a, "walk", 3, 0.25f) == "start0 end0 " && a.time == 0);

    t.begin("entity: from one clip to another");
    a = fresh;
    (void)play(m, a, "walk", 3, 0.1f);
    (void)play(m, a, "hit", 1, 0.1f);
    VF_CHECK(t, a.blend == 0 && strings::get(a.from) == "walk");
    (void)play(m, a, "hit", 1, 0.1f);
    VF_CHECK(t, std::abs(a.blend - 0.2f) < 1e-5f);
    (void)play(m, a, "sway", 1, 0.1f); // too early to have seen "hit"
    VF_CHECK(t, strings::get(a.from) == "walk");
    (void)play(m, a, "sway", 8, 0.1f);
    VF_CHECK(t, a.blend == 1);
    model::Pose p, q;
    p.set({1, {0, 0, 0}, {0, 350, 0}, {1, 1, 1}});
    q.set({1, {4, 0, 0}, {0, 10, 0}, {1, 1, 1}});
    const model::BonePose half = model::blend_pose(p, q, 0.5f).get(1);
    VF_CHECK(t, std::abs(half.location[0] - 2) < 1e-4f &&
                    std::abs(std::remainder(half.rotation[1], 360.0f)) < 1e-2f);
    VF_CHECK(t, model::blend_pose(p, q, 0) == p && model::blend_pose(p, q, 1) == q);
}

void picture(Runner& t) {
    t.begin("entity: between two ticks, in a hand, with a shadow");
    World w;
    std::string error;
    VF_CHECK(t, w.e.entities.models.add("t:walker", walker(), nullptr, &error));
    world::VoxelType stone;
    stone.name = "t:stone";
    stone.flags = world::kVoxelSolid | world::kVoxelFullCube;
    VF_CHECK(t, w.e.voxels.registry.build({stone}, &error));
    world::VoxelState state = 0;
    VF_CHECK(t, w.e.voxels.registry.find_state("t:stone", &state, &error));
    (void)w.e.voxels.world.create_chunk({0, 0, 0});
    w.e.voxels.world.fill_box({{0, 0, 0}, {31, 0, 31}}, world::kBlocks, state);
    const VfStringId name = strings::intern("t:walker");
    const VfEntity a = w.spawn({10.5, 1, 10.5}), item = w.spawn({});
    w.set(a, w.e.entities.model, VfModelRef{name});
    w.set(a, w.e.entities.velocity, VfVelocity{{30, 0, 0}, 0}); // a metre per tick
    w.set(a, w.e.entities.anim, VfAnim{strings::intern("hit"), 1, 0, 0, 0, 0, 0, 0, 1, 0});
    w.set(item, w.e.entities.model, VfModelRef{name});
    w.set(item, w.e.entities.attach, VfAttach{a, strings::intern("arm"), {}, {}, 1});
    w.e.paused = true;
    w.tick();
    VF_CHECK(t, std::abs(w.get<VfTransform>(a, w.e.entities.transform)->pos.x - 11.5) < 1e-5);
    render::Scene s;
    s.camera.target = {10, 1, 10};
    s.camera.distance = 5;
    w.e.view.tick_part = 0.5f;
    show_entities(w.e, &s);
    VF_CHECK(t, s.entities.parts.size() == 2);
    const auto at = [&](usize part) { // where the origin of the part is, in the world
        const model::Affine& m = s.entities.parts[part].to;
        return VfDVec3{static_cast<f64>(m.m[0][3]) + s.entities.origin.x,
                       static_cast<f64>(m.m[1][3]) + s.entities.origin.y,
                       static_cast<f64>(m.m[2][3]) + s.entities.origin.z};
    };
    if (s.entities.parts.size() == 2) {
        const usize hand = std::abs(at(0).z - 10.5) > 0.5 ? 0 : 1;
        VF_CHECK(t, std::abs(at(1 - hand).x - 11.0) < 1e-3); // half way
        // The arm is 16 voxels long and turned by 90 degrees about X: the item is a metre along +Z.
        VF_CHECK(t, std::abs(at(hand).z - 11.5) < 1e-3 && std::abs(at(hand).y - 1) < 1e-3);
    }
    VF_CHECK(t, !s.entities.shadows.empty() && s.entities.shadows[0].strength > 0.45f);
    // A jump is not a walk.
    VfTransform far = *w.get<VfTransform>(a, w.e.entities.transform);
    far.pos.x = 25;
    w.set(a, w.e.entities.transform, far);
    s.entities = {};
    show_entities(w.e, &s);
    VF_CHECK(t, s.entities.parts.size() == 2 && std::max(at(0).x, at(1).x) > 24.9);
    w.e.world.destroy(a); // the item is on its own again
    s.entities = {};
    show_entities(w.e, &s);
    VF_CHECK(t, s.entities.parts.size() == 1);
}

void walking(Runner& t) {
    t.begin("entity: many walk alike on any number of threads");
    u64 hashes[3] = {};
    const u32 threads[3] = {1, 4, 8};
    for (int k = 0; k < 3; ++k) {
        World w(threads[k]);
        std::string error;
        (void)w.e.entities.models.add("t:walker", walker(), nullptr, &error);
        u64 seed = 3;
        for (int i = 0; i < 3000; ++i) {
            const VfEntity id =
                w.spawn({static_cast<f64>(next(seed) % 500), 1, static_cast<f64>(next(seed) % 500)});
            w.set(id, w.e.entities.model, VfModelRef{strings::intern("t:walker")});
            w.set(id, w.e.entities.velocity,
                  VfVelocity{{static_cast<f32>(next(seed) % 5), 0, static_cast<f32>(next(seed) % 5)}, 30});
            w.set(id, w.e.entities.anim,
                  VfAnim{strings::intern(i % 2 == 0 ? "walk" : "sway"), 1, 0.2f, 0, 0, 0, 0, 0, 1, 0});
            if (i % 3 == 0) {
                w.persistent(id);
            }
        }
        for (int i = 0; i < 60; ++i) {
            w.tick();
        }
        u32 n = 0;
        const EventChannel& c = *w.e.events.get(w.e.entities.clip_event);
        const u8* data = w.e.events.read(c, 0, &n);
        hashes[k] = ecs::hash_bytes(data, usize{n} * sizeof(VfClipEvent), w.e.world.hash());
        VF_CHECK(t, c.sent_total > 1000 && c.dropped_total == 0);
    }
    VF_CHECK(t, hashes[0] == hashes[1] && hashes[1] == hashes[2]);
}

} // namespace

void run_entity_tests(vf::test::Runner& t) {
    search(t);
    numbers(t);
    sleeping(t);
    clips(t);
    picture(t);
    walking(t);
}
