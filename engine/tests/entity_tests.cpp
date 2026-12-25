// Entities in the world: search, numbers, sleep, clips, held items (engine/src/entity, app/entities).
#include "api/engine_api.h"
#include "app/engine.h"
#include "core/compress.h"
#include "core/strings.h"
#include "platform/platform.h"
#include "render/renderer.h"
#include "test.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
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
    // Back before the change was over: the same mix of the same two clips, walked the other way.
    (void)play(m, a, "walk", 4, 0.1f);
    const f32 share = a.blend, walked = a.time;
    (void)play(m, a, "sway", 1, 0.1f);
    VF_CHECK(t, strings::get(a.playing) == "sway" && strings::get(a.from) == "walk");
    VF_CHECK(t, std::abs(a.blend - (1 - share + 0.2f)) < 1e-5f);
    VF_CHECK(t, std::abs(a.from_time - (walked + 0.1f)) < 1e-5f);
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

// One model, many looks: options of parts, colours, the size of a voxel (ADR-061).
void looks(Runner& t) {
    t.begin("entity: each shows its own parts and colours of one model");
    World w;
    std::string error;
    model::Model m = model::Model::make_default("person");
    m.voxel_size = 1.0f / 32.0f;
    m.palette.resize(1);
    const auto color = [&](const char* name, u8 r, u8 g, u8 b) {
        model::PaletteEntry c;
        c.name = name, c.r = r, c.g = g, c.b = b, c.a = 255;
        m.palette.push_back(c);
    };
    color("hair", 100, 50, 0);
    color("hair.1", 50, 25, 10);
    color("skin", 200, 150, 100);
    color("lonely.1", 1, 2, 3); // a shade of nothing
    m.parts[0].volume.fill_box({{-4, 0, -4}, {3, 63, 3}}, 3);
    const auto part = [&](const char* name, bool visible) {
        model::Part p;
        p.id = m.next_part_id++;
        p.name = p.option = name;
        p.visible = visible;
        p.volume.fill_box({{-4, 60, -4}, {3, 65, 3}}, 1);
        m.parts.push_back(std::move(p));
    };
    part("hair/long", true);
    part("hair/short", false);
    VF_CHECK(t, w.e.entities.models.add("t:person", std::move(m), nullptr, &error));
    const entity::EntityModel& p = *w.e.entities.models.find(strings::intern("t:person"));
    VF_CHECK(t, (p.slots.size() == 2 && p.slot(strings::intern("hair"))->entries == std::vector<u32>{1, 2}));
    VF_CHECK(t, !p.slot(strings::intern("lonely")) && !p.slot(0) && p.radius > 2 && p.radius < 4);

    const VfModelRef ref{p.id};
    VfVariant red{};
    red.show[3] = strings::intern("hair/short"); // the order and gaps do not matter
    red.show[9] = strings::intern("hair/unknown");
    red.slot[0] = strings::intern("hair"), red.rgb[0] = 0xC80A14;
    red.slot[1] = strings::intern("nothing"), red.rgb[1] = 0xFFFFFF;
    VfVariant bald{};
    const VfEntity ids[4] = {w.spawn({0, 0, 0}), w.spawn({1, 0, 0}), w.spawn({2, 0, 0}), w.spawn({3, 0, 0})};
    for (const VfEntity id : ids) {
        w.set(id, w.e.entities.model, ref);
    }
    w.set(ids[1], w.e.entities.variant, red);
    w.set(ids[2], w.e.entities.variant, red);
    w.set(ids[3], w.e.entities.variant, bald);
    w.tick();
    const auto draw = [&] {
        render::Scene s;
        s.camera.target = {2, 1, 0};
        s.camera.distance = 6;
        show_entities(w.e, &s);
        return s;
    };
    render::Scene s = draw();
    const auto at = [&](f64 x) { // parts of the entity that stands there
        std::vector<render::EntityPart> out;
        for (const render::EntityPart& q : s.entities.parts) {
            if (std::abs(static_cast<f64>(q.to.m[0][3]) + s.entities.origin.x - x) < 0.1) {
                out.push_back(q);
            }
        }
        return out;
    };
    const auto rgb = [&](const render::EntityPart& q, u32 index) {
        return s.entities.palette[(q.palette + index) * 2] & 0xFFFFFFu; // 0xBBGGRR
    };
    const auto plain = at(0), one = at(1), two = at(2), none = at(3);
    VF_CHECK(t, plain.size() == 2 && one.size() == 2 && two.size() == 2 && none.size() == 1);
    if (plain.size() == 2 && one.size() == 2 && two.size() == 2 && none.size() == 1) {
        VF_CHECK(t, plain[1].source == 1 && one[1].source == 2 && one[1].layer > one[0].layer);
        VF_CHECK(t, one[0].palette == two[0].palette && one[0].palette != plain[0].palette);
        VF_CHECK(t, none[0].palette == plain[0].palette && none[0].source == 0);
        VF_CHECK(t, rgb(plain[1], 1) == 0x003264u && rgb(one[1], 1) == 0x140AC8u);
        VF_CHECK(t, rgb(one[1], 2) == 0x1E0564u); // half as light; blue was 0: the difference is added
        VF_CHECK(t, rgb(one[0], 3) == rgb(plain[0], 3));
        VF_CHECK(t, std::abs(plain[0].to.m[1][1] - 1.0f / 32.0f) < 1e-6f);
    }
    // A tint goes with every part and touches no palette.
    w.set(ids[0], w.e.entities.tint, VfTint{0xFF2010, 0.5f});
    w.set(ids[1], w.e.entities.tint, VfTint{0xFFFFFF, 0});
    w.tick();
    s = draw();
    const auto flash = at(0), calm = at(1);
    VF_CHECK(t, flash.size() == 2 && flash[0].tint == 0x80FF2010u && flash[1].tint == 0x80FF2010u);
    VF_CHECK(t, calm.size() == 2 && calm[0].tint == 0);
    const usize size = s.entities.palette.size();
    const u32 revision = s.entities.palette_revision;
    s = draw();
    VF_CHECK(t, s.entities.palette.size() == size && s.entities.palette_revision == revision);

    t.begin("entity: an item keeps its size in the hand of a finer model");
    model::Model tool = model::Model::make_default("tool"); // 1/16
    tool.parts[0].volume.fill_box({{0, 0, 0}, {1, 1, 1}}, 1);
    VF_CHECK(t, w.e.entities.models.add("t:tool", std::move(tool), nullptr, &error));
    const VfEntity item = w.spawn({});
    w.set(item, w.e.entities.model, VfModelRef{strings::intern("t:tool")});
    w.set(item, w.e.entities.attach, VfAttach{ids[0], 0, {0, 1.5f, 0}, {}, 1});
    s = draw();
    bool found = false;
    for (const render::EntityPart& q : s.entities.parts) {
        found = found || (std::abs(q.to.m[1][1] - 1.0f / 16.0f) < 1e-6f &&
                          std::abs(static_cast<f64>(q.to.m[1][3]) + s.entities.origin.y - 1.5) < 1e-4);
    }
    VF_CHECK(t, found);

    t.begin("entity: thousands of looks do not pile up");
    usize most = 0;
    for (u32 i = 0; i < 9000; ++i) {
        red.rgb[0] = i;
        w.set(ids[1], w.e.entities.variant, red);
        if (i % 3000 == 0 || i > 8100) {
            most = std::max(most, draw().entities.palette.size());
        } else {
            (void)draw();
        }
    }
    VF_CHECK(t, most <= (8192 + 16) * 10 && draw().entities.palette_revision > revision);
}

void layers(Runner& t) {
    t.begin("entity: a blow over a walk, and where the tip of the thing in the hand is");
    World w;
    std::string error;
    model::Model m = walker(); // the arm of the walk stands at 0, "hit" turns it by 90 degrees
    model::Bone leg;
    leg.id = m.rig.next_bone_id++;
    leg.name = "leg";
    leg.tail = {0, 16, 0};
    m.rig.bones.push_back(leg);
    model::Key k;
    k.value = {-90, 0, 0};
    for (model::Clip& c : m.rig.clips) {
        if (c.name == "walk") {
            c.set_key(leg.id, model::Channel::Rotation, k);
        }
    }
    VF_CHECK(t, w.e.entities.models.add("t:walker", std::move(m), nullptr, &error));
    const VfModelRef model{strings::intern("t:walker")};
    const VfEntity a = w.spawn({10, 1, 10}), item = w.spawn({});
    const VfStringId arm = strings::intern("arm");
    w.set(a, w.e.entities.model, model);
    w.set(a, w.e.entities.anim, VfAnim{strings::intern("walk"), 1, 0, 0, 0, 0, 0, 0, 1, 0});
    VfAnimOver over{};
    over.speed = over.blend = 1;
    over.fade = 0.4f;
    over.bone = arm;
    w.set(a, w.e.entities.anim_over, over);
    w.set(item, w.e.entities.model, model);
    w.set(item, w.e.entities.attach, VfAttach{a, arm, {}, {}, 1});
    w.e.dt = 0.1f;
    const auto point = [&](VfEntity id, const char* bone, VfVec3 offset, VfDVec3 want) {
        VfDVec3 at{};
        const VfPointQuery q{id, bone ? strings::intern(bone) : 0u, offset};
        return find_point(*point_finder(w.e), q, &at) &&
               std::abs(at.x - want.x) + std::abs(at.y - want.y) + std::abs(at.z - want.z) < 1e-4;
    };
    w.tick();
    VF_CHECK(t, point(a, "arm", {}, {10, 2, 10}) && point(a, "leg", {}, {10, 1, 9}));
    VF_CHECK(t, point(item, nullptr, {0, 1, 0}, {10, 3, 10}) && point(item, "arm", {}, {10, 3, 10}));
    VF_CHECK(t, !point(a, "tail", {}, {}) && !point(12345, nullptr, {}, {}));

    auto* o = const_cast<VfAnimOver*>(w.get<VfAnimOver>(a, w.e.entities.anim_over));
    o->clip = strings::intern("hit");
    w.tick(); // it fades in, the first time too
    VF_CHECK(t, o->blend == 0 && point(a, "arm", {}, {10, 2, 10}));
    w.tick();
    w.tick(); // half way
    VF_CHECK(t, point(a, "arm", {}, {10, 1 + std::sqrt(0.5), 10 + std::sqrt(0.5)}));
    w.tick();
    w.tick();
    VF_CHECK(t, point(a, "arm", {}, {10, 1, 11}) && point(a, "leg", {}, {10, 1, 9})); // the leg goes on
    VF_CHECK(t, point(item, nullptr, {0, 1, 0}, {10, 1, 12}));

    o->clip = 0;
    o->turn = {45, 0, 0};
    w.tick();
    VF_CHECK(t, o->turned.x == 45 && o->turned_before.x == 0);
    for (int i = 0; i < 5; ++i) {
        w.tick();
    }
    VF_CHECK(t, o->playing == 0 && point(a, "arm", {}, {10, 1 + std::sqrt(0.5), 10 + std::sqrt(0.5)}));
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

VfStr text(const char* s) {
    return VfStr{s, std::char_traits<char>::length(s)};
}

VfFieldDesc field(const char* name, u32 type, u32 offset, u32 len = 1) {
    VfFieldDesc f{};
    f.name = text(name), f.type = type, f.offset = offset, f.array_len = len;
    return f;
}

VfTypeDesc described(const char* name, u32 size, u32 align, const std::vector<VfFieldDesc>& fields) {
    VfTypeDesc d{};
    d.struct_size = sizeof(d), d.name = text(name), d.version = 1, d.size = size, d.align = align;
    d.fields = fields.data(), d.field_count = static_cast<u32>(fields.size());
    return d;
}

bool core_content(VfEngine& e) {
    const std::string packs[] = {"engine/tests/content/core"};
    return load_voxel_content(e, packs);
}

u64 whole_hash(VfEngine& e) { // world.hash
    const ecs::EntityNames names = entity_names(e);
    u64 h = e.world.hash(&names);
    for (const ResourceEntry* r : e.resources.all()) {
        h = ecs::hash_value(r->type, r->data, h, &names);
    }
    return e.voxels.world.hash(e.entities.sleep.hash(h));
}

struct Things { // every kind of field that does not go to the disk as it is; padding in between
    u8 small;
    VfEntity friends[2];
    VfStringId words[3];
    u32 state;
};
const std::vector<VfFieldDesc> kThings = {field("small", VF_FIELD_U8, offsetof(Things, small)),
                                          field("friends", VF_FIELD_ENTITY, offsetof(Things, friends), 2),
                                          field("words", VF_FIELD_STRING_ID, offsetof(Things, words), 3),
                                          field("state", VF_FIELD_VOXEL_STATE, offsetof(Things, state))};

void remove_save(const std::string& dir) {
    for (const std::string& f : platform::dir_list(dir + "/regions")) {
        (void)platform::file_delete(dir + "/regions/" + f);
    }
    for (const std::string& f : platform::dir_list(dir)) {
        (void)platform::file_delete(dir + "/" + f);
    }
    (void)platform::dir_remove_empty(dir + "/regions");
    (void)platform::dir_remove_empty(dir);
}

void saving(Runner& t) {
    t.begin("entity: a save brings back entities, sleepers, resources, tick and seed");
    const std::string dir =
        platform::temp_dir() + "vf_state_" + std::to_string(platform::process_id()) + "_full";
    std::string error;
    VfComponentId things = 0;
    VfResourceId table = 0;
    const auto prepare = [&](World& w) {
        VF_CHECK(t, core_content(w.e));
        VF_CHECK(t,
                 w.e.world.register_component(described("t:things", sizeof(Things), alignof(Things), kThings),
                                              &things, &error) == VF_OK);
        VF_CHECK(t, w.e.resources.add(described("t:table", sizeof(Things), alignof(Things), kThings), nullptr,
                                      &table, &error) == VF_OK);
    };
    World a;
    prepare(a);
    a.e.tick = 1234;
    a.e.world_seed = 99;
    world::VoxelState log = 0;
    VF_CHECK(t, a.e.voxels.registry.find_state("core:log[axis=x]", &log, &error));
    (void)a.e.voxels.world.create_chunk({0, 0, 0});
    const VfEntity one = a.spawn({1, 2, 3}), two = a.spawn({4, 5, 6}), three = a.spawn({7, 8, 9}),
                   passing = a.spawn({1, 1, 1}), dead = a.spawn({1, 1, 1});
    for (const VfEntity id : {one, two, three}) {
        a.persistent(id);
    }
    a.e.world.set(one, a.c(a.e.entities.awake), nullptr);
    a.e.world.destroy(dead);
    a.set(one, things, Things{7, {two, dead}, {strings::intern("bread"), 0, strings::intern("хлеб")}, log});
    a.set(two, things, Things{8, {one, passing}, {}, 0});
    const Things value{9, {one, 0}, {strings::intern("gold"), 0, 0}, log};
    std::memcpy(a.e.resources.get(table)->data, &value, sizeof(value));
    begin_entity_tick(a.e);
    a.e.entities.sleep.put(a.e.world, three, 3, {50, 0, 0}, entity_references(a.e));
    a.e.world.destroy(three);
    // Not part of the world: gone after the load, so gone before the hash.
    VF_CHECK(t, start_world_save(a.e, dir, true, false, &error) == VF_OK);
    VF_CHECK(t, a.e.voxels.save.last_counts.entities == 3 && a.e.voxels.save.last_counts.asleep == 1 &&
                    a.e.voxels.save.last_counts.left_out == 1);
    a.e.world.destroy(passing);
    const u64 want = whole_hash(a.e);

    World b; // another process: other ids, other texts, somebody already there
    (void)strings::intern("another text first");
    for (int i = 0; i < 5; ++i) {
        b.persistent(b.spawn({0, 0, 0}));
    }
    prepare(b);
    LoadReport report;
    VF_CHECK(t, load_world(b.e, dir, false, &report, &error) == VF_OK);
    VF_CHECK(t, whole_hash(b.e) == want);
    VF_CHECK(t, b.e.tick == 1234 && b.e.world_seed == 99 && b.e.entities.next_number == 4);
    VF_CHECK(t, b.e.world.entity_count() == 2 && b.e.entities.sleep.contains(3));
    const VfEntity b1 = entity_by_number(b.e, 1), b2 = entity_by_number(b.e, 2);
    const auto* got = b1 ? b.get<Things>(b1, things) : nullptr;
    VF_CHECK(t, got && got->small == 7 && got->friends[0] == b2 && got->friends[1] == 0 &&
                    strings::get(got->words[2]) == "хлеб" && got->state == log);
    VF_CHECK(t, static_cast<const Things*>(b.e.resources.get(table)->data)->friends[0] == b1);
    // Again over itself, the way a quick load does, with the camera on somebody.
    b.e.view.follow = b2;
    VF_CHECK(t, load_world(b.e, dir, false, &report, &error) == VF_OK && whole_hash(b.e) == want);
    VF_CHECK(t, b.e.view.follow == entity_by_number(b.e, 2) && b.e.view.follow != b2);

    t.begin("entity: fields of the content outlive a load, old fields find their new place");
    {
        World c;
        VF_CHECK(t, core_content(c.e));
        std::vector<VfFieldDesc> fields = {field("fresh", VF_FIELD_F32, 0), field("tiny", VF_FIELD_U8, 4),
                                           field("friends", VF_FIELD_ENTITY, 8, 2)};
        const f32 seven = 7;
        fields[0].default_value = &seven;
        fields[1].renamed_from = text("small");
        struct Changed {
            f32 fresh;
            u8 tiny;
            VfEntity friends[2];
        };
        VF_CHECK(t, c.e.world.register_component(described("t:things", sizeof(Changed), 8, fields), &things,
                                                 &error) == VF_OK);
        VF_CHECK(t, c.e.resources.add(described("t:table", sizeof(Things), alignof(Things), kThings), nullptr,
                                      &table, &error) == VF_OK);
        ResourceEntry& r = *c.e.resources.get(table);
        static_cast<Things*>(r.data)->small = 77;
        r.configured.insert("small");
        VF_CHECK(t, load_world(c.e, dir, false, &report, &error) == VF_OK);
        const auto* now = static_cast<const Things*>(r.data);
        VF_CHECK(t, now->small == 77 && strings::get(now->words[0]) == "gold");
        const VfEntity c1 = entity_by_number(c.e, 1);
        const auto* changed = c1 ? c.get<Changed>(c1, things) : nullptr;
        VF_CHECK(t, changed && changed->fresh == 7 && changed->tiny == 7 &&
                        changed->friends[0] == entity_by_number(c.e, 2));
    }

    t.begin("entity: a load that fails changes nothing");
    World d; // without the game
    VF_CHECK(t, core_content(d.e));
    d.persistent(d.spawn({0, 0, 0}));
    begin_entity_tick(d.e);
    const u64 before = whole_hash(d.e);
    VF_CHECK(t, load_world(d.e, dir, false, &report, &error) != VF_OK &&
                    error.find("component t:things") != std::string::npos &&
                    error.find("resource t:table") != std::string::npos);
    VF_CHECK(t, whole_hash(d.e) == before && d.e.tick == 0);
    VF_CHECK(t, load_world(d.e, dir, true, &report, &error) == VF_OK && report.missing.size() == 2 &&
                    d.e.world.entity_count() == 2);

    const std::string file = dir + "/state.1.vfs";
    std::string good;
    VF_CHECK(t, platform::file_read_all(file, &good, 1u << 30, &error));
    const u64 whole = whole_hash(b.e);
    std::string body;
    VF_CHECK(t, compress::zstd_decompress(std::string_view(good).substr(8), 1u << 30, &body, &error));
    u64 seed = 3;
    for (usize i = 0; i < 80; ++i) {
        std::string bad = good;
        if (i < 60) {
            bad[i < 20 ? i : next(seed) % bad.size()] ^= static_cast<char>(1 << next(seed) % 8);
        } else {
            bad.resize(good.size() * (i - 60) / 20);
        }
        (void)platform::file_write_atomic(file, bad, &error);
        if (load_world(b.e, dir, true, &report, &error) == VF_OK) {
            // A few bits of a zstd frame mean nothing: then the contents are whole.
            std::string same;
            VF_CHECK(t, compress::zstd_decompress(std::string_view(bad).substr(8), 1u << 30, &same, &error) &&
                            same == body);
        }
    }
    VF_CHECK(t, whole_hash(b.e) == whole);
    // Damage that the checksum does not see: the body itself is wrong. Only that nothing crashes.
    for (int i = 0; i < 3000; ++i) {
        std::string bad = body;
        bad[next(seed) % bad.size()] = static_cast<char>(next(seed));
        const std::string bytes = good.substr(0, 8) + compress::zstd_compress(bad, 1);
        entity::WorldState out;
        std::vector<std::string> missing;
        (void)entity::decode_state(bytes, b.e.voxels.registry, &out, &missing, &error);
    }

    t.begin("entity: only the state of the last save stays on the disk");
    (void)platform::file_write_atomic(file, good, &error);
    VF_CHECK(t, start_world_save(a.e, "", false, false, &error) == VF_OK);
    VF_CHECK(t, !platform::file_exists(file) && platform::file_exists(dir + "/state.2.vfs"));
    VF_CHECK(t, load_world(b.e, dir, false, &report, &error) == VF_OK && whole_hash(b.e) == whole_hash(a.e));
    remove_save(dir);
}

void old_saves(Runner& t) {
    t.begin("entity: saves of every format open (engine/tests/saves)");
    World w;
    VF_CHECK(t, core_content(w.e));
    w.persistent(w.spawn({0, 0, 0}));
    begin_entity_tick(w.e);
    LoadReport report;
    std::string error;
    VF_CHECK(t, load_world(w.e, "engine/tests/saves/format_1", false, &report, &error) == VF_OK);
    VF_CHECK(t, !report.has_state && report.manifest.tick == 5 && w.e.voxels.world.chunk_count() == 2);
    VF_CHECK(t, w.e.world.entity_count() == 1 && w.e.tick == 0); // voxels only: the rest stays
    world::VoxelState log = 0;
    u32 there = 0;
    VF_CHECK(t, w.e.voxels.registry.find_state("core:log[axis=x]", &log, &error) &&
                    w.e.voxels.world.get({-5, 9, 7}, world::kBlocks, &there) && there == log);

    VF_CHECK(t, load_world(w.e, "engine/tests/saves/format_2", false, &report, &error) == VF_OK);
    VF_CHECK(t, report.has_state && w.e.tick == 5 && w.e.world_seed == 77 && w.e.world.entity_count() == 2);
    const VfEntity keeper = entity_by_number(w.e, 1), held = entity_by_number(w.e, 2);
    VF_CHECK(t,
             keeper && held && w.get<VfAttach>(held, w.e.entities.attach)->to == keeper &&
                 w.get<VfTransform>(keeper, w.e.entities.transform)->pos.x == 3.5 &&
                 strings::get(w.get<VfModelRef>(keeper, w.e.entities.model)->model) == "block:core:granite");
}

} // namespace

void run_entity_tests(vf::test::Runner& t) {
    search(t);
    numbers(t);
    sleeping(t);
    clips(t);
    picture(t);
    looks(t);
    layers(t);
    walking(t);
    saving(t);
    old_saves(t);
}
