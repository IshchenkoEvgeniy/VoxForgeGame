// vf_bench — engine benchmark stand (`cargo xtask bench`, docs/rules/performance.md).
//
// Each case builds an engine without a game, registers components, events and systems through the
// same VfEngineApi / VfSystemDesc a game uses (C function pointers stand in for Rust trampolines),
// runs warm-up ticks and then measures the wall time of every tick (all six phases with their sync
// points). Results go to stdout and, with --out, to JSON; with --baseline a case more than 10%
// slower than the baseline fails, and so does a case over its budget.
//
//   vf_bench [--filter <substr>] [--ticks N] [--threads N] [--out <json>] [--baseline <json>]
//            [--update-baseline]
#include "api/engine_api.h"
#include "app/engine.h"
#include "app/physics.h"
#include "command/commands.h"
#include "core/json.h"
#include "core/strings.h"
#include "mesh/mesher.h"
#include "model/evaluate.h"
#include "model/file.h"
#include "model/mesh_export.h"
#include "model/ops.h"
#include "model/rig.h"
#include "model/tri_mesh.h"
#include "model/voxelize.h"
#include "platform/platform.h"
#include "render/renderer.h"
#include "world/light.h"
#include "world/light_probe.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include <yyjson.h>

namespace {

using vf::u32;
using vf::u64;

constexpr VfStr lit(const char* s) {
    return VfStr{s, std::char_traits<char>::length(s)};
}

const VfEngineApi& api() {
    return *vf::api::engine_api();
}

struct Vec3f {
    float x, y, z;
};
struct Health {
    float value;
};
struct Ping {
    VfEntity who;
    u32 value;
    u32 pad;
};

const VfFieldDesc kVecFields[] = {
    {lit("x"), VF_FIELD_F32, 0, 1, 0, {}, {}, {}, nullptr, nullptr},
    {lit("y"), VF_FIELD_F32, 4, 1, 0, {}, {}, {}, nullptr, nullptr},
    {lit("z"), VF_FIELD_F32, 8, 1, 0, {}, {}, {}, nullptr, nullptr},
};
const VfFieldDesc kHealthFields[] = {{lit("value"), VF_FIELD_F32, 0, 1, 0, {}, {}, {}, nullptr, nullptr}};
const VfFieldDesc kPingFields[] = {
    {lit("who"), VF_FIELD_ENTITY, 0, 1, 0, {}, {}, {}, nullptr, nullptr},
    {lit("value"), VF_FIELD_U32, 8, 1, 0, {}, {}, {}, nullptr, nullptr},
};

VfTypeDesc type(const char* name, u32 size, u32 align, const VfFieldDesc* fields, u32 count) {
    VfTypeDesc d{};
    d.struct_size = sizeof(VfTypeDesc);
    d.name = lit(name);
    d.version = 1;
    d.size = size;
    d.align = align;
    d.fields = fields;
    d.field_count = count;
    return d;
}

// One engine for one case.
struct Bench {
    VfEngine e;
    VfComponentId pos = 0, vel = 0, health = 0;
    VfEventId ping = 0;
    std::vector<VfEntity> spawned; // churn case: real ids of the entities spawned last tick
    std::vector<VfEntity> fresh;   // churn case: provisional ids (unused after the sync point)
    // model cases
    std::vector<std::string> calls; // prepared command params
    std::string text, bin;          // a saved model
    u64 model_hash = 0, last_hash = 0;
    u64 iteration = 0;
    // mesher case
    vf::voxel::Volume volume;
    std::vector<vf::IVec3> bricks;
    std::unique_ptr<vf::mesh::Scratch> scratch;
    std::unique_ptr<vf::mesh::BrickMesh> mesh;
    std::vector<u64> glass;
    std::vector<vf::world::LightTraits> traits;
    vf::world::LightScratch light_scratch;
    std::vector<vf::u16> light;
    std::vector<vf::i32> roof;
    u64 quads = 0;
    // world cases
    std::vector<VfVoxelEdit> edits;
    std::vector<u32> values;
    u64 changes = 0;
    vf::world::WorldSnapshot snapshot;

    explicit Bench(u32 threads) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        std::string error;
        const VfTypeDesc p = type("b:pos", sizeof(Vec3f), 4, kVecFields, 3);
        const VfTypeDesc v = type("b:vel", sizeof(Vec3f), 4, kVecFields, 3);
        const VfTypeDesc h = type("b:health", sizeof(Health), 4, kHealthFields, 1);
        e.world.register_component(p, &pos, &error);
        e.world.register_component(v, &vel, &error);
        e.world.register_component(h, &health, &error);
        e.registration_open = true;
        const VfTypeDesc ev = type("b:ping", sizeof(Ping), 8, kPingFields, 2);
        api().event_register(&e, &ev, 20000, &ping);
        e.registration_open = false;
    }

    void spawn(u32 n) {
        const vf::ecs::ComponentEntry* comps[] = {e.world.component(pos), e.world.component(vel),
                                                  e.world.component(health)};
        for (u32 i = 0; i < n; ++i) {
            const float f = static_cast<float>(i % 1000);
            const Vec3f p{f, 0, -f}, v{1.0f, 0.5f, -0.25f};
            const Health h{100.0f};
            const void* data[] = {&p, &v, &h};
            VfEntity id = 0;
            e.world.create_with(1, comps, data, 3, &id);
        }
    }

    void add(const char* name, VfPhaseId phase, std::vector<VfTermDesc> terms, VfSystemFn fn, u32 flags = 0) {
        VfSystemDesc d{};
        d.struct_size = sizeof(VfSystemDesc);
        d.name = lit(name);
        d.phase = phase;
        d.terms = terms.data();
        d.term_count = static_cast<u32>(terms.size());
        d.every_n_ticks = 1;
        d.flags = flags;
        d.fn = fn;
        d.user = this;
        std::string error;
        if (e.systems.add(d, vf::kOwnerGame, e.world, e.resources, nullptr, &error) != VF_OK) {
            std::fprintf(stderr, "vf_bench: system %s rejected: %s\n", name, error.c_str());
        }
    }

    void tick() {
        ++e.tick;
        e.events.begin_tick(e.tick);
        for (VfPhaseId phase = VF_PHASE_BEGIN_TICK; phase <= VF_PHASE_END_TICK; ++phase) {
            e.systems.run_phase(e, phase, e.tick, e.dt);
        }
    }
};

Bench& bench(void* user) {
    return *static_cast<Bench*>(user);
}

// ---- systems ----

VfResult sys_move(VfSystemCtx*, const VfIter* it, void*) { // Write<pos>, Read<vel>
    auto* p = static_cast<Vec3f*>(it->columns[0]);
    const auto* v = static_cast<const Vec3f*>(it->columns[1]);
    for (u32 i = 0; i < it->count; ++i) {
        p[i].x += v[i].x * it->dt;
        p[i].y += v[i].y * it->dt;
        p[i].z += v[i].z * it->dt;
    }
    return VF_OK;
}

VfResult sys_drag(VfSystemCtx*, const VfIter* it, void*) { // Write<vel>
    auto* v = static_cast<Vec3f*>(it->columns[0]);
    for (u32 i = 0; i < it->count; ++i) {
        v[i].x *= 0.999f;
        v[i].y *= 0.999f;
        v[i].z *= 0.999f;
    }
    return VF_OK;
}

VfResult sys_decay(VfSystemCtx*, const VfIter* it, void*) { // Write<health>
    auto* h = static_cast<Health*>(it->columns[0]);
    for (u32 i = 0; i < it->count; ++i) {
        h[i].value = h[i].value > 0.01f ? h[i].value - 0.01f : 100.0f;
    }
    return VF_OK;
}

// Every 10th entity sends a ping (batched per call).
VfResult sys_send_pings(VfSystemCtx* ctx, const VfIter* it, void* user) {
    Ping buf[128];
    u32 n = 0;
    for (u32 i = 0; i < it->count; i += 10) {
        buf[n++] = Ping{it->entities[i], i, 0};
        if (n == 128) {
            if (const VfResult r = api().events_send(ctx, bench(user).ping, buf, n); r != VF_OK) {
                return r;
            }
            n = 0;
        }
    }
    return n > 0 ? api().events_send(ctx, bench(user).ping, buf, n) : VF_OK;
}

VfResult sys_read_pings(VfSystemCtx* ctx, const VfIter*, void* user) {
    const void* data = nullptr;
    u32 n = 0;
    if (const VfResult r = api().events_read(ctx, bench(user).ping, &data, &n); r != VF_OK) {
        return r;
    }
    u64 sum = 0;
    for (u32 i = 0; i < n; ++i) {
        sum += static_cast<const Ping*>(data)[i].value;
    }
    return sum == ~0ull ? VF_ERR_UNKNOWN : VF_OK; // keep the loop
}

// Destroys last tick's entities and spawns 10k new ones (structural changes via the buffer).
VfResult sys_churn(VfSystemCtx* ctx, const VfIter*, void* user) {
    Bench& b = bench(user);
    if (!b.spawned.empty()) {
        if (const VfResult r =
                api().entities_destroy(ctx, b.spawned.data(), static_cast<u32>(b.spawned.size()));
            r != VF_OK) {
            return r;
        }
    }
    b.spawned.clear(); // refilled with the real ids by b:collect after the sync point
    b.fresh.resize(10000);
    const VfComponentId comps[] = {b.pos, b.vel};
    if (const VfResult r = api().entities_spawn(ctx, comps, 2, nullptr, 10000, b.fresh.data()); r != VF_OK) {
        return r;
    }
    return VF_OK;
}

// Provisional ids become real at the sync point: re-read them from the world after the tick.
VfResult sys_churn_collect(VfSystemCtx*, const VfIter* it, void* user) {
    Bench& b = bench(user);
    for (u32 i = 0; i < it->count; ++i) {
        b.spawned.push_back(it->entities[i]);
    }
    return VF_OK;
}

void voxel_volume_256(vf::voxel::Volume& v) {
    using vf::IVec3;
    vf::model::PrimitiveDesc d;
    d.shape = vf::model::Shape::Ellipsoid;
    d.box = {{0, 0, 0}, {255, 255, 255}};
    vf::u64 changed = 0;
    std::string error;
    vf::model::draw_primitive(v, d, vf::model::EditMode::Add, 1, &changed, &error);
    v.apply_box({{0, 0, 0}, {255, 255, 255}}, true, [](IVec3 p, vf::u16 old) {
        return old ? static_cast<vf::u16>(1 + ((p.x / 4 + p.y / 4 + p.z / 4) & 7)) : old;
    });
    vf::u32 rng = 1;
    v.apply_box({{100, 100, 0}, {163, 163, 40}}, true, [&](IVec3, vf::u16 old) {
        rng = rng * 1664525u + 1013904223u;
        return old ? static_cast<vf::u16>(1 + (rng >> 24) % 30) : old;
    });
}

// ---- model cases (editor, chapter 11 budgets) ----

// A 256^3 model as an editor sees it: a solid ellipsoid (uniform bricks inside) with an 8-colour
// pattern (4-bit paletted bricks), plus a box of noise on one side (8-bit bricks).
vf::model::Document& model_256(Bench& b) {
    using namespace vf::model;
    if (!b.e.commands.find("model.brush")) {
        vf::register_model_commands(b.e);
        vf::register_generate_commands(b.e);
    }
    Model m = Model::make_default("bench");
    voxel_volume_256(m.parts[0].volume);
    for (vf::model::Part& p : m.parts) {
        p.volume.compact();
    }
    return b.e.models.create(std::move(m));
}

void bench_modifier(Bench& b, vf::model::ModifierType type,
                    std::initializer_list<vf::model::ParamValue> values) {
    vf::model::Part& p = model_256(b).model.parts[0];
    vf::model::Modifier m = vf::model::make_modifier(type);
    std::copy(values.begin(), values.end(), m.values.begin());
    m.id = p.next_modifier_id++;
    p.modifiers.push_back(m);
}

void run_modifier(Bench& b) { // forget the key: the whole stack is computed again
    vf::model::Model& m = b.e.models.active()->model;
    m.parts[0].result.key = 0;
    vf::model::evaluate(m, &b.e.jobs);
}

// Figures of 13 parts on 12 bones in a square of 100 m, walking and playing a clip.
void bench_entities(Bench& b, u32 n) {
    vf::register_entity_types(b.e);
    vf::model::Model m = vf::model::Model::make_default("figure");
    vf::model::Clip clip;
    clip.id = m.rig.next_clip_id++;
    clip.name = "walk";
    clip.length = 24;
    clip.events = {{0, "step"}, {12, "step"}};
    m.parts[0].volume.fill_box({{-2, 0, -2}, {1, 3, 1}}, 1);
    for (u32 i = 0; i < 12; ++i) {
        vf::model::Bone bone;
        bone.id = m.rig.next_bone_id++;
        bone.name = "b" + std::to_string(i);
        bone.parent = i == 0 ? 0 : 1 + (i - 1) / 2;
        bone.head = {0, static_cast<float>(i), 0};
        bone.tail = {0, static_cast<float>(i + 1), 0};
        m.rig.bones.push_back(bone);
        for (int k = 0; k < 3; ++k) {
            vf::model::Key key;
            key.frame = k * 12;
            key.value = {k == 1 ? 30.0f : -30.0f, 0, 5};
            clip.set_key(bone.id, vf::model::Channel::Rotation, key);
        }
        vf::model::Part p = m.parts[0];
        p.id = m.next_part_id++;
        p.name = bone.name;
        p.bone = bone.id;
        m.parts.push_back(p);
    }
    m.rig.clips.push_back(clip);
    std::string error;
    if (!b.e.entities.models.add("b:figure", std::move(m), nullptr, &error)) {
        std::fprintf(stderr, "vf_bench: %s\n", error.c_str());
    }
    const vf::EntityRuntime& r = b.e.entities;
    const VfModelRef model{vf::strings::intern("b:figure")};
    const VfAnim anim{vf::strings::intern("walk"), 1, 0.2f, 0, 0, 0, 0, 0, 1, 0};
    for (u32 i = 0; i < n; ++i) {
        VfEntity id = 0;
        b.e.world.create(1, &id);
        const VfTransform t{{static_cast<double>(i * 37 % 100), 1, static_cast<double>(i * 61 % 97)}, {}, 1};
        const VfVelocity v{{i % 2 == 0 ? 0.1f : -0.1f, 0, 0}, 30};
        b.e.world.set(id, *b.e.world.component(r.transform), &t);
        b.e.world.set(id, *b.e.world.component(r.velocity), &v);
        b.e.world.set(id, *b.e.world.component(r.model), &model);
        b.e.world.set(id, *b.e.world.component(r.anim), &anim);
        b.spawned.push_back(id);
    }
}

void bench_world(Bench& b);

// Bodies on a floor with bumps, half of them against something.
void bench_bodies(Bench& b, u32 n) {
    vf::register_entity_types(b.e);
    bench_world(b);
    vf::world::EditBuffer edits;
    for (int i = 0; i < 1500; ++i) {
        const vf::IVec3 p{i * 37 % 64, 64 + i % 5 / 4, i * 61 % 64};
        edits.fill({{p, p}, vf::world::kBlocks, 1});
    }
    const vf::world::EditBuffer* list[] = {&edits};
    (void)vf::apply_voxel_edits(b.e, list);
    const vf::EntityRuntime& r = b.e.entities;
    for (u32 i = 0; i < n; ++i) {
        VfEntity id = 0;
        b.e.world.create(1, &id);
        const VfTransform t{
            {static_cast<double>(i % 20) * 3 + 2, 67, static_cast<double>(i / 20) * 3 + 2}, {}, 1};
        const VfVelocity v{{static_cast<float>(i % 3) - 1, 0, static_cast<float>(i % 5) - 2}, 0};
        const VfBody body{0.6f, 1.8f, 0.6f, 24, 3, 0, 0};
        b.e.world.set(id, *b.e.world.component(r.transform), &t);
        b.e.world.set(id, *b.e.world.component(r.velocity), &v);
        b.e.world.set(id, *b.e.world.component(r.body), &body);
    }
}

// Everybody fell to the floor and nobody through it.
bool bench_stand(Bench& b) {
    bool ok = true;
    b.e.world.query_each(b.e.entities.q_transform, [&](const VfEntity*, u32 count, void* const* columns) {
        const auto* t = static_cast<const VfTransform*>(columns[0]);
        const auto* body = static_cast<const VfBody*>(columns[1]);
        for (u32 i = 0; i < count; ++i) {
            ok = ok && t[i].pos.y >= 64 && t[i].pos.y <= 66 && (body[i].flags & VF_BODY_GROUND) != 0;
        }
    });
    return ok;
}

bool bench_walked(Bench& b) {
    const vf::EventChannel& c = *b.e.events.get(b.e.entities.clip_event);
    return c.sent_total > 10000 && c.dropped_total == 0;
}

// The planks family (7 shapes, 239 states) on its stand.
void bench_family(Bench& b) {
    std::string error;
    vf::blocks::Family f;
    f.name = "oak";
    f.material.push_back({"main", "planks", "#b08650", "", ""});
    for (const char* shape : {"block", "slab", "stairs", "fence", "gate", "wall", "tile"}) {
        f.members.emplace_back();
        f.members.back().shape = shape;
    }
    vf::blocks::Library& lib = b.e.blocks.library;
    if (!lib.init(&error) || !lib.put_family(std::move(f), false, &error)) {
        std::printf("family: %s\n", error.c_str());
    }
}

void bench_layout(Bench& b) {
    std::string error;
    const std::vector<const vf::blocks::LoadedFamily*> all{b.e.blocks.library.families()[0].get()};
    if (!b.e.blocks.bench.layout(all, &error)) {
        std::printf("layout: %s\n", error.c_str());
    }
    b.e.blocks.open = true;
}

// A ball of 131k triangles, 1 unit in radius: the usual size of a downloaded model.
const vf::model::Rig& bench_rig() {
    using namespace vf::model;
    static const Rig rig = [] {
        Rig r;
        Clip c;
        c.id = 1;
        c.length = 310;
        for (u32 i = 0; i < 64; ++i) {
            const vf::f32 y = static_cast<vf::f32>(i);
            r.bones.push_back({i + 1, std::format("bone{}", i), i / 2, {0, y, 0}, {0, y + 1, 0}});
            for (const Channel ch : {Channel::Location, Channel::Rotation, Channel::Scale}) {
                for (vf::i32 k = 0; k < 32; ++k) {
                    Key key;
                    key.frame = k * 10;
                    key.value = {1.0f + 0.1f * static_cast<vf::f32>(k % 5), 1.5f, 1.0f};
                    c.set_key(i + 1, ch, key);
                }
            }
        }
        r.clips.push_back(std::move(c));
        return r;
    }();
    return rig;
}

const vf::model::TriMesh& bench_mesh() {
    static const vf::model::TriMesh mesh = [] {
        vf::model::TriMesh m;
        m.materials.push_back({{0.8f, 0.3f, 0.1f, 1.0f}, -1, true, 0.0f});
        m.objects.push_back({"ball", {}});
        constexpr int n = 256;
        auto at = [](int i, int j) {
            const double a = 3.14159265358979 * i / n, c = 3.14159265358979 * (j % (2 * n)) / n;
            return vf::model::MeshVertex{
                {std::sin(a) * std::cos(c), std::cos(a), std::sin(a) * std::sin(c)}, {0, 0}, {1, 1, 1}};
        };
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < 2 * n; ++j) {
                if (i + 1 < n) {
                    m.objects[0].triangles.push_back({{at(i, j), at(i + 1, j + 1), at(i + 1, j)}, 0});
                }
                if (i > 0) {
                    m.objects[0].triangles.push_back({{at(i, j), at(i, j + 1), at(i + 1, j + 1)}, 0});
                }
            }
        }
        return m;
    }();
    return mesh;
}

void run_model_command(Bench& b, const char* name, const std::string& json) {
    yyjson_doc* doc = yyjson_read(json.data(), json.size(), 0);
    vf::JsonWriter out;
    std::string error;
    const VfResult r = vf::execute_command(b.e, "bench", name, yyjson_doc_get_root(doc), out, &error);
    yyjson_doc_free(doc);
    if (r != VF_OK) {
        std::fprintf(stderr, "vf_bench: %s failed: %s\n", name, error.c_str());
    }
}

// ---- world cases (docs/rules/performance.md) ----

// 8 x 4 x 8 loaded chunks: stone with veins below, air above.
void bench_world(Bench& b) {
    const std::string packs[] = {"engine/tests/content/core"};
    if (!vf::load_voxel_content(b.e, packs)) {
        std::fprintf(stderr, "vf_bench: run it from the engine root (content packs)\n");
        return;
    }
    vf::world::VoxelWorld& w = b.e.voxels.world;
    vf::world::EditBuffer edits;
    for (int i = 0; i < 256; ++i) {
        (void)w.create_chunk({i % 8, i / 64, i / 8 % 8});
    }
    edits.fill({{{0, 0, 0}, {255, 63, 255}}, vf::world::kBlocks, 1});
    for (int i = 0; i < 4000; ++i) {
        const vf::IVec3 p{i * 37 % 252, i * 11 % 60, i * 101 % 252};
        edits.fill({{p, p + vf::IVec3{3, 3, 3}}, vf::world::kBlocks, 2 + static_cast<u32>(i % 4)});
    }
    const vf::world::EditBuffer* list[] = {&edits};
    (void)vf::apply_voxel_edits(b.e, list);
}

// 16 x 8 x 16 chunks, all of them with several states.
void bench_big_world(Bench& b) {
    bench_world(b);
    vf::world::VoxelWorld& w = b.e.voxels.world;
    for (int i = 0; i < 2048; ++i) {
        (void)w.create_chunk({i % 16, i / 256, i / 16 % 16});
    }
    vf::world::EditBuffer edits;
    for (int i = 0; i < 2048 * 16; ++i) {
        const u32 at = (static_cast<u32>(i) * 2654435761u) >> 6; // 26 bits: 512 x 256 x 512 voxels
        const vf::IVec3 p{static_cast<int>(at & 511), static_cast<int>(at >> 18),
                          static_cast<int>(at >> 9 & 511)};
        edits.fill({{p, p + vf::IVec3{5, 5, 5}}, vf::world::kBlocks, 1 + static_cast<u32>(i % 9)});
    }
    const vf::world::EditBuffer* list[] = {&edits};
    (void)vf::apply_voxel_edits(b.e, list);
}

// 10k scattered edits per tick: every edit changes its voxel (the value depends on the tick).
VfResult sys_edit_voxels(VfSystemCtx* ctx, const VfIter* it, void* user) {
    Bench& b = bench(user);
    b.edits.resize(10000);
    for (u32 i = 0; i < 10000; ++i) {
        const u32 at = (i * 2654435761u) >> 9; // 23 bits: distinct positions all over the world
        b.edits[i] = {
            {static_cast<int>(at & 255), static_cast<int>(at >> 16), static_cast<int>(at >> 8 & 255)},
            VF_CHANNEL_BLOCKS,
            1 + static_cast<u32>(it->tick % 2)};
    }
    return api().voxels_edit(ctx, b.edits.data(), 10000);
}

VfResult on_voxels(VfSystemCtx*, const VfVoxelChange*, uint32_t n, void* user) {
    bench(user).changes += n;
    return VF_OK;
}

// ---- cases ----

struct Case {
    const char* name;
    const char* what;
    double budget_ms; // 0 = no budget
    std::function<void(Bench&)> setup;
    // Proves the work was done (a fast case that silently skipped its systems would be worthless).
    std::function<bool(Bench&, u64 ticks)> verify;
    // Operation cases: measured `step` instead of a tick, with their own iteration counts.
    std::function<void(Bench&)> step = nullptr;
    u32 iterations = 0; // 0: --ticks
    u32 warmup = 50;
    std::function<void(Bench&)> settle = nullptr; // after every step, not measured
};

struct Result {
    std::string name;
    double mean = 0, p50 = 0, p99 = 0, max = 0, budget = 0, baseline = 0;
    bool over_budget = false, regression = false, verified = false;
};

std::vector<Case> cases() {
    return {
        {"ecs.tick_100k_3sys", "100k entities (pos, vel, health), 3 systems: move, drag, decay", 2.0,
         [](Bench& b) {
             b.spawn(100000);
             b.add("b:move", VF_PHASE_TICK, {{b.pos, VF_ACCESS_WRITE}, {b.vel, VF_ACCESS_READ}}, sys_move);
             b.add("b:drag", VF_PHASE_TICK, {{b.vel, VF_ACCESS_WRITE}}, sys_drag);
             b.add("b:decay", VF_PHASE_TICK, {{b.health, VF_ACCESS_WRITE}}, sys_decay);
         },
         [](Bench& b, u64 ticks) {
             // Every entity moved by v * dt per tick (v shrinks by drag); x started at i % 1000.
             double sum = 0;
             const vf::ecs::ComponentEntry* with[] = {b.e.world.component(b.pos)};
             b.e.world.each_table(with, 1, nullptr, 0, [&](const VfEntity*, u32 n, void* const* cols) {
                 for (u32 i = 0; i < n; ++i) {
                     sum += static_cast<const Vec3f*>(cols[0])[i].x;
                 }
             });
             const double start = 100.0 * 499.5 * 1000.0;
             return sum > start + 100000.0 * ticks * b.e.dt * 0.5;
         }},
        {"events.10k_per_tick", "100k entities, ~10k events per tick sent in Tick, read in PostTick", 0.0,
         [](Bench& b) {
             b.spawn(100000);
             b.add("b:send", VF_PHASE_TICK, {{b.pos, VF_ACCESS_READ}}, sys_send_pings);
             b.add("b:read", VF_PHASE_POST_TICK, {}, sys_read_pings);
         },
         [](Bench& b, u64 ticks) {
             const vf::EventChannel* c = b.e.events.get(b.ping);
             // Every 10th row of every task chunk: a little over 10k per tick, the same every tick.
             return c->sent_this_tick >= 10000 && c->sent_total == ticks * c->sent_this_tick &&
                    c->dropped_total == 0;
         }},
        {"ecs.churn_10k", "spawn 10k and destroy 10k entities per tick through the command buffer", 0.0,
         [](Bench& b) {
             b.add("b:churn", VF_PHASE_TICK, {}, sys_churn);
             b.add("b:collect", VF_PHASE_POST_TICK, {{b.pos, VF_ACCESS_READ}, {b.health, VF_ACCESS_WITHOUT}},
                   sys_churn_collect, VF_SYSTEM_FLAG_MAIN_THREAD); // one task at a time
         },
         [](Bench& b, u64) { return b.e.world.entity_count() == 10000 && b.spawned.size() == 10000; }},
        {"world.edit_10k", "10k scattered voxel edits from a system, with a change subscription", 2.0,
         [](Bench& b) {
             bench_world(b);
             b.add("b:edit", VF_PHASE_TICK, {}, sys_edit_voxels, VF_SYSTEM_FLAG_VOXEL_EDIT);
             VfVoxelSubscriptionDesc d{};
             d.struct_size = sizeof(d);
             d.name = lit("b:watch");
             d.fn = on_voxels;
             d.user = &b;
             b.e.registration_open = true;
             api().voxel_subscribe(&b.e, &d);
             b.e.registration_open = false;
         },
         [](Bench& b, u64 ticks) {
             return b.changes >= ticks * 9900 && b.e.voxels.changed_total >= b.changes &&
                    b.e.voxels.not_loaded_total == 0;
         }},
        {"world.fill_128", "fill a 128^3 box (2M voxels, not aligned to chunks) with alternating states", 1.0,
         [](Bench& b) { bench_world(b); },
         [](Bench& b, u64) {
             u32 v = 0;
             return b.e.voxels.world.get({130, 100, 130}, vf::world::kBlocks, &v) &&
                    v == 1 + (b.iteration - 1) % 2;
         },
         [](Bench& b) {
             vf::world::EditBuffer edits;
             edits.fill(
                 {{{10, 0, 10}, {137, 127, 137}}, vf::world::kBlocks, 1 + static_cast<u32>(b.iteration % 2)});
             const vf::world::EditBuffer* list[] = {&edits};
             (void)vf::apply_voxel_edits(b.e, list);
         }},
        {"world.settle_1k", "1024 fences placed or removed in one batch, their neighbour rules included", 5.0,
         [](Bench& b) {
             const std::string packs[] = {"examples/content/nature"};
             std::string error;
             vf::world::VoxelState fence = 0;
             if (vf::load_voxel_content(b.e, packs) &&
                 b.e.voxels.registry.find_state("nature:oak_fence", &fence, &error)) {
                 b.values.assign(1, fence);
             }
             for (int i = 0; i < 9; ++i) {
                 (void)b.e.voxels.world.create_chunk({i % 3, 0, i / 3});
             }
         },
         [](Bench& b, u64 runs) { return !b.values.empty() && b.changes >= runs * 1024; },
         [](Bench& b) {
             vf::world::EditBuffer edits;
             const u32 state = b.iteration % 2 == 0 ? b.values.front() : 0;
             edits.fill({{{20, 5, 20}, {51, 5, 51}}, vf::world::kBlocks, state});
             const vf::world::EditBuffer* list[] = {&edits};
             b.changes += vf::apply_voxel_edits(b.e, list).changed;
         }},
        {"world.read_box_64", "voxels_read_box of 64^3 across 27 chunks", 1.0,
         [](Bench& b) {
             bench_world(b);
             b.values.resize(64 * 64 * 64);
         },
         [](Bench& b, u64) { return b.values.front() != 0 && b.values.back() == 0; },
         [](Bench& b) {
             VfSystemCtx ctx{};
             ctx.engine = &b.e;
             (void)api().voxels_read_box(&ctx, {{10, 10, 10}, {74, 74, 74}}, VF_CHANNEL_BLOCKS,
                                         b.values.data(), b.values.size());
         }},
        {"world.snapshot_2k", "main-thread part of a save: snapshot of 2048 changed chunks", 1.0,
         [](Bench& b) { bench_big_world(b); },
         [](Bench& b, u64) { return b.changes == 2048 && b.e.voxels.world.chunk_count() == 2048; },
         [](Bench& b) { b.changes = vf::world::take_snapshot(b.e.voxels.world, true).chunks.size(); }},
        {"world.snapshot_64k", "snapshot of a world with 65536 loaded chunks, nothing changed", 1.0,
         [](Bench& b) {
             for (int i = 0; i < 65536; ++i) {
                 (void)b.e.voxels.world.create_chunk({i % 64, i / 4096, i / 64 % 64});
             }
             (void)vf::world::take_snapshot(b.e.voxels.world, true);
         },
         [](Bench& b, u64) { return b.changes == 0; },
         [](Bench& b) { b.changes = vf::world::take_snapshot(b.e.voxels.world, false).chunks.size(); }},
        {"world.capture_state", "main-thread part of a save: 10k awake and 50k sleeping entities", 15.0,
         [](Bench& b) {
             vf::register_entity_types(b.e);
             vf::EntityRuntime& r = b.e.entities;
             const auto spawn = [&](u32 n) {
                 const vf::ecs::ComponentEntry* comps[] = {
                     b.e.world.component(r.transform), b.e.world.component(r.velocity),
                     b.e.world.component(r.body),      b.e.world.component(r.model),
                     b.e.world.component(r.anim),      b.e.world.component(r.persistent)};
                 std::vector<VfEntity> ids(n);
                 b.e.world.create_with(n, comps, nullptr, 6, ids.data());
                 vf::number_entities(b.e);
                 return ids;
             };
             const vf::entity::References refs = vf::entity_references(b.e);
             int i = 0;
             for (const VfEntity id : spawn(50000)) {
                 r.sleep.put(b.e.world, id, refs.number_of(refs.user, id), {i % 100, 0, i / 100}, refs);
                 b.e.world.destroy(id);
                 ++i;
             }
             (void)spawn(10000);
         },
         [](Bench& b, u64) { return b.changes == 60000; },
         [](Bench& b) {
             vf::StateCounts counts;
             (void)vf::capture_state(b.e, &counts);
             b.changes = counts.entities;
         }},
        {"world.encode_region", "one region file of 512 chunks (background thread): palettes, zstd level 3",
         0,
         [](Bench& b) {
             bench_big_world(b);
             b.snapshot = vf::world::take_snapshot(b.e.voxels.world, true);
         },
         [](Bench& b, u64) { return b.text.size() > 100000 && b.changes == 512; },
         [](Bench& b) {
             std::vector<const vf::world::ChunkSnapshot*> chunks;
             for (const vf::world::ChunkSnapshot& c : b.snapshot.chunks) {
                 if (vf::world::region_of(c.coord) == vf::IVec3{0, 0, 0}) {
                     chunks.push_back(&c);
                 }
             }
             u32 total = 0;
             std::string error;
             (void)vf::world::encode_region({&b.e.voxels.registry, b.snapshot.channels}, {0, 0, 0}, chunks,
                                            "", &b.text, &total, &error);
             b.changes = total;
         },
         20, 2},
        {"world.generate_chunk", "one chunk with surface, veins, caves and fluid; one thread", 2.0,
         [](Bench& b) { bench_world(b); }, [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             // Chunks around the surface of core:hills: none of them is trivially air.
             const int i = static_cast<int>(b.iteration % 256);
             const vf::worldgen::Terrain* t = b.e.voxels.find_terrain("core:hills");
             const auto c =
                 vf::worldgen::generate_chunk(*t, 1, b.e.voxels.channels, {i % 16, i / 128, i / 16 % 8});
             b.changes += c->channel(vf::world::kBlocks) != nullptr;
         }},
        {"world.generate_forest", "one chunk with biomes, trees and flowers; one thread", 2.0,
         [](Bench& b) { bench_world(b); }, [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             const int i = static_cast<int>(b.iteration % 256);
             const vf::worldgen::Terrain* t = b.e.voxels.find_terrain("core:woods");
             const auto c =
                 vf::worldgen::generate_chunk(*t, 1, b.e.voxels.channels, {i % 16, i / 128 - 1, i / 16 % 8});
             b.changes += c->channel(vf::world::kBlocks) != nullptr;
         }},
        {"world.generate_caves",
         "one chunk under the ground with tunnels, halls, clefts and ores; one thread", 2.0,
         [](Bench& b) { bench_world(b); }, [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             const int i = static_cast<int>(b.iteration % 256);
             const vf::worldgen::Terrain* t = b.e.voxels.find_terrain("core:caverns");
             const auto c =
                 vf::worldgen::generate_chunk(*t, 1, b.e.voxels.channels, {i % 16, i / 128 - 1, i / 16 % 8});
             b.changes += c->channel(vf::world::kBlocks) != nullptr;
         }},
        {"world.generate_sites", "one chunk with houses and dungeons around it, layouts too; one thread", 2.0,
         [](Bench& b) { bench_world(b); }, [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             const int i = static_cast<int>(b.iteration % 256);
             const vf::worldgen::Terrain* t = b.e.voxels.find_terrain("core:ruins");
             if (i == 0) {
                 t->site_cache->known.clear();
             }
             const auto c =
                 vf::worldgen::generate_chunk(*t, 1, b.e.voxels.channels, {i % 16, i / 128, i / 16 % 8});
             b.changes += c->channel(vf::world::kBlocks) != nullptr;
         }},
        {"world.sample_far", "a tile of the far land with every tree on it, 66 x 66 cells of 4; one thread",
         5.0, [](Bench& b) { bench_world(b); }, [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             constexpr vf::i32 kSide = 66, kStep = 4;
             const int i = static_cast<int>(b.iteration % 64);
             std::vector<vf::world::FarCell> cells(kSide * kSide);
             std::vector<vf::world::FarTree> trees;
             vf::worldgen::sample_far(*b.e.voxels.find_terrain("core:woods"), 1, i % 8 * 256, i / 8 * 256,
                                      kStep, kSide, cells.data(), &trees);
             b.changes += trees.size();
         }},
        {"world.generate_mountains", "one chunk of a recipe with mountains, peaks and cliffs; one thread",
         2.0, [](Bench& b) { bench_world(b); }, [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             const int i = static_cast<int>(b.iteration % 256);
             const vf::worldgen::Terrain* t = b.e.voxels.find_terrain("core:alps");
             const auto c =
                 vf::worldgen::generate_chunk(*t, 1, b.e.voxels.channels, {i % 16, 1 + i / 128, i / 16 % 8});
             b.changes += c->channel(vf::world::kBlocks) != nullptr;
         }},
        {"world.stream_move",
         "streaming at full speed: ticks without a pause wait for the chunk jobs (radius 12, height 3, "
         "8 voxels per tick)",
         0,
         [](Bench& b) {
             bench_world(b);
             vf::create_world(b.e, b.e.voxels.find_terrain("core:hills"), 1);
             std::string error;
             (void)b.e.voxels.streamer.set_source({"cam", {0, 40, 0}, 12, 3}, &error);
             while (!b.e.voxels.streamer.idle()) {
                 b.e.voxels.streamer.tick(b.e.voxels.world, b.e.jobs);
             }
         },
         [](Bench& b, u64) {
             return b.e.voxels.streamer.stats().unloaded > 0 && b.e.voxels.world.chunk_count() < 6000;
         },
         [](Bench& b) {
             std::string error;
             (void)b.e.voxels.streamer.set_source({"cam", {static_cast<int>(b.iteration) * 8, 40, 0}, 12, 3},
                                                  &error);
             b.e.voxels.streamer.tick(b.e.voxels.world, b.e.jobs);
         }},
        {"world.stream_idle", "tick of streaming when all 3087 wanted chunks are loaded", 0.2,
         [](Bench& b) {
             bench_world(b);
             vf::create_world(b.e, b.e.voxels.find_terrain("core:hills"), 1);
             std::string error;
             (void)b.e.voxels.streamer.set_source({"cam", {0, 40, 0}, 12, 3}, &error);
             while (!b.e.voxels.streamer.idle()) {
                 b.e.voxels.streamer.tick(b.e.voxels.world, b.e.jobs);
             }
         },
         [](Bench& b, u64) { return b.e.voxels.world.chunk_count() == 3087; },
         [](Bench& b) { b.e.voxels.streamer.tick(b.e.voxels.world, b.e.jobs); }},
        {"model.sculpt_r16_256",
         "model.sculpt draw, radius 16, one dab on the surface of a 256^3 model through the command", 2.0,
         [](Bench& b) { model_256(b); },
         [](Bench& b, u64) { return b.e.models.active()->history.steps().size() > 0; },
         [](Bench& b) {
             const vf::i32 i = static_cast<vf::i32>(b.e.models.active()->history.steps().size() % 16);
             run_model_command(b, "model.sculpt",
                               std::format("{{\"points\":[[{},{},{}]],\"radius\":16,\"strength\":{}}}",
                                           128 + 4 * i, 250, 100 + 3 * i, i % 2 == 0 ? 2 : -2));
         },
         100},
        {"mesh.voxelize_128", "a 131k-triangle ball -> 128^3 voxels with colours", 400.0,
         [](Bench&) { bench_mesh(); }, [](Bench& b, u64) { return b.e.models.documents().empty(); },
         [](Bench&) {
             vf::model::Model m;
             vf::model::VoxelizeStats stats;
             std::string error;
             vf::model::VoxelizeDesc d;
             d.resolution = 128;
             if (!vf::model::voxelize(bench_mesh(), d, &m, &stats, &error) || stats.voxels < 1'000'000) {
                 std::fprintf(stderr, "vf_bench: voxelize failed: %s\n", error.c_str());
             }
         },
         20},
        {"mesh.export_glb_256", "a 256^3 model -> .glb in memory", 150.0, [](Bench& b) { model_256(b); },
         [](Bench& b, u64) { return b.e.models.active() != nullptr; },
         [](Bench& b) {
             std::string data, error;
             vf::model::MeshStats stats;
             if (!vf::model::export_gltf(b.e.models.active()->model, true, &data, &stats, &error)) {
                 std::fprintf(stderr, "vf_bench: export failed: %s\n", error.c_str());
             }
         },
         20},
        {"model.pose_64", "a clip of 64 bones, 3 channels x 32 keys each: curves -> pose -> bone matrices",
         0.1, [](Bench&) { bench_rig(); }, [](Bench& b, u64) { return b.e.models.documents().empty(); },
         [](Bench&) {
             static vf::f32 frame = 0;
             static vf::model::Pose pose;
             static std::vector<vf::model::Affine> matrices;
             frame = frame > 300 ? 0.0f : frame + 0.37f;
             vf::model::apply_clip(bench_rig().clips[0], frame, &pose);
             vf::model::bone_matrices(bench_rig(), pose, &matrices);
             if (matrices.size() != 64 || matrices[63].identity()) {
                 std::fprintf(stderr, "vf_bench: the pose was not evaluated\n");
             }
         }},
        {"model.brush_r8_256",
         "model.brush, sphere radius 8, one stamp on the surface of a 256^3 model through the "
         "command (params, undo step with zstd delta)",
         1.0,
         [](Bench& b) {
             model_256(b);
             // 64 points spread over the ellipsoid surface; add red, then paint blue on the next round,
             // so every application changes voxels.
             for (int k = 0; k < 64; ++k) {
                 const double y = 1.0 - 2.0 * (k + 0.5) / 64.0, r = std::sqrt(1.0 - y * y), t = k * 2.39996;
                 const int px = static_cast<int>(127.5 + 127.0 * r * std::cos(t));
                 const int py = static_cast<int>(127.5 + 127.0 * y);
                 const int pz = static_cast<int>(127.5 + 127.0 * r * std::sin(t));
                 char buf[160];
                 std::snprintf(buf, sizeof(buf), "{\"points\":[[%d,%d,%d]],\"radius\":8,\"color\":\"red\"}",
                               px, py, pz);
                 b.calls.push_back(buf);
                 std::snprintf(buf, sizeof(buf),
                               "{\"points\":[[%d,%d,%d]],\"radius\":8,\"color\":\"blue\",\"mode\":\"paint\"}",
                               px, py, pz);
                 b.calls.push_back(buf);
             }
         },
         [](Bench& b, u64 runs) {
             // One undo step per application: every stamp changed voxels and was recorded.
             const vf::model::Document* d = b.e.models.active();
             return d && d->history.steps().size() == runs && d->history.evicted() == 0;
         },
         [](Bench& b) {
             const u64 k = b.iteration % 64, round = b.iteration / 64;
             run_model_command(b, "model.brush", b.calls[k * 2 + (round & 1)]);
         },
         1000, 20},
        {"blocks.build_family", "planks family rebuilt after an edit: 7 shapes, 239 states", 30.0,
         [](Bench& b) { bench_family(b); },
         [](Bench& b, u64) { return b.e.blocks.library.families()[0]->blocks.types.size() == 7; },
         [](Bench& b) {
             std::string error;
             (void)b.e.blocks.library.put_family(b.e.blocks.library.families()[0]->source, true, &error);
         },
         50, 5},
        {"blocks.stand_rebuild", "layout of the planks stand with its rules, shown as voxels again", 60.0,
         [](Bench& b) { bench_family(b); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].volume.count() > 0; },
         [](Bench& b) {
             bench_layout(b);
             b.e.blocks.shown_revision = 0;
             vf::sync_stand(b.e, true);
         },
         20, 2},
        {"blocks.stand_game",
         "a changed family as in the game: baked in memory, loaded, the stand in a world", 60.0,
         [](Bench& b) {
             bench_family(b);
             bench_layout(b);
         },
         [](Bench& b, u64) { return b.changes > 0; },
         [](Bench& b) {
             std::string error;
             (void)b.e.blocks.library.put_family(b.e.blocks.library.families()[0]->source, true, &error);
             b.changes = vf::sync_stand_game(b.e) != nullptr;
         },
         20, 2},
        {"boxes.paint", "one pixel of a 32 px texture on a model of 64 boxes, shown again", 5.0,
         [](Bench& b) {
             if (!b.e.commands.find("box.new")) {
                 vf::register_box_commands(b.e);
             }
             std::string list;
             for (int k = 0; k < 64; ++k) {
                 list += (k ? "," : "") +
                         ("{\"from\":[" + std::to_string(k % 8 * 2) + ",0," + std::to_string(k / 8 * 2) +
                          "],\"to\":[" + std::to_string(k % 8 * 2 + 1) + ",16," +
                          std::to_string(k / 8 * 2 + 1) + "]}");
             }
             run_model_command(b, "box.new", "{\"discard\":true}");
             run_model_command(b, "box.texture.add",
                               "{\"slot\":\"main\",\"size\":[32,32],\"color\":\"#806040\"}");
             run_model_command(b, "box.add", "{\"elements\":[" + list + "]}");
         },
         [](Bench& b, u64) { return b.e.boxes.plates.size() == 384 && b.e.boxes.undo.size() > 2; },
         [](Bench& b) {
             run_model_command(b, "box.texture.paint",
                               b.iteration & 1
                                   ? "{\"slot\":\"main\",\"points\":[[9,9]],\"color\":\"#ff0000\"}"
                                   : "{\"slot\":\"main\",\"points\":[[9,9]],\"color\":\"#00ff00\"}");
         },
         200, 5},
        {"blocks.place", "one block placed and removed on the planks stand: rules, voxels", 1.0,
         [](Bench& b) {
             bench_family(b);
             bench_layout(b);
             vf::sync_stand(b.e, true);
         },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].volume.count() > 0; },
         [](Bench& b) {
             std::string error;
             const vf::blocks::LoadedFamily* f = nullptr;
             vf::blocks::Cell c;
             vf::blocks::Bench& s = b.e.blocks.bench;
             (void)b.e.blocks.library.resolve("oak_wall", &f, &c, &error);
             s.begin();
             (void)s.place({1, 4, 1}, *f, c, &error);
             s.commit(false);
             vf::sync_stand(b.e, false);
             s.begin();
             s.erase({1, 4, 1});
             s.commit(false);
             vf::sync_stand(b.e, false);
         },
         200, 20},
        {"modifier.hollow_256", "hollow with 2-voxel walls, whole 256^3 part, all threads", 30.0,
         [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Hollow, {{{2}}}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) { run_modifier(b); }, 20, 2},
        {"modifier.thicken_256", "thicken by 3 voxels (sphere), whole 256^3 part, all threads", 100.0,
         [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Thicken, {{{3}}}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) { run_modifier(b); }, 20, 2},
        {"modifier.smooth_256", "smooth, radius 1, whole 256^3 part, all threads", 40.0,
         [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Smooth, {}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) { run_modifier(b); }, 20, 2},
        {"modifier.noise_256", "noise displacement by 3 voxels, whole 256^3 part, all threads", 200.0,
         [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Noise, {{{3}}}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) { run_modifier(b); }, 20, 2},
        {"modifier.mirror_256", "mirror across the middle, whole 256^3 part, all threads", 40.0,
         [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Mirror, {{{0}}, {{128}}, {{1}}}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) { run_modifier(b); }, 20, 2},
        {"modifier.twist_256", "twist by 90 degrees (resampling), whole 256^3 part, all threads", 100.0,
         [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Twist, {}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) { run_modifier(b); }, 20, 2},
        {"modifier.window_frame_256",
         "main thread of the editor window for one voxel edited in a 256^3 part with a modifier: snapshot "
         "for the background job and installing its result (the job itself is not counted)",
         5.0, [](Bench& b) { bench_modifier(b, vf::model::ModifierType::Hollow, {{{2}}}); },
         [](Bench& b, u64) { return b.e.models.active()->model.parts[0].result.volume.count() > 0; },
         [](Bench& b) {
             vf::model::Document& d = *b.e.models.active();
             ++b.iteration;
             d.model.parts[0].volume.set({128, 200, 128}, static_cast<vf::u16>(1 + b.iteration % 8));
             b.e.modifiers.update(&d.model, d.id, b.e.jobs);
         },
         20, 2, [](Bench& b) { b.e.jobs.wait_idle(); }},
        {"model.open_256", "parse and decode a saved 256^3 model (.vfmodel.toml + .vfmodel.bin) from memory",
         100.0,
         [](Bench& b) {
             vf::model::Model m = vf::model::Model::make_default("bench");
             voxel_volume_256(m.parts[0].volume);
             m.parts[0].volume.compact();
             b.text = vf::model::model_to_toml(m, 1, "bench.vfmodel.bin");
             b.bin = vf::model::model_to_bin(m);
             b.model_hash = m.hash();
         },
         [](Bench& b, u64) {
             vf::model::Model m;
             u32 active = 0;
             std::string error;
             return vf::model::model_from_files(b.text, "bench.vfmodel.toml", b.bin, &m, &active, &error) &&
                    m.hash() == b.model_hash;
         },
         [](Bench& b) {
             vf::model::Model m;
             u32 active = 0;
             std::string error;
             vf::model::model_from_files(b.text, "bench.vfmodel.toml", b.bin, &m, &active, &error);
         },
         20, 2},
        {"mesh.brick_256",
         "binary greedy mesh of one 32^3 brick of the 256^3 model (gather with borders + mesh), "
         "cycling over the bricks that have faces",
         0.15,
         [](Bench& b) {
             voxel_volume_256(b.volume);
             b.scratch = std::make_unique<vf::mesh::Scratch>();
             b.mesh = std::make_unique<vf::mesh::BrickMesh>();
             for (const vf::IVec3 br : b.volume.sorted_bricks()) {
                 vf::mesh::gather(b.volume, br, b.scratch.get());
                 vf::mesh::mesh_brick(b.scratch.get(), b.mesh.get());
                 if (!b.mesh->empty()) {
                     b.bricks.push_back(br);
                 }
             }
         },
         [](Bench& b, u64 runs) { return !b.bricks.empty() && b.quads >= runs; },
         [](Bench& b) {
             const vf::IVec3 br = b.bricks[b.iteration % b.bricks.size()];
             vf::mesh::gather(b.volume, br, b.scratch.get());
             vf::mesh::mesh_brick(b.scratch.get(), b.mesh.get());
             b.quads += b.mesh->quads.size();
         },
         2000, 50},
        {"light.chunk", "light of one 32^3 chunk with caves, a surface and lamps around it", 3.0,
         [](Bench& b) {
             bench_world(b);
             b.traits = vf::world::light_traits(b.e.voxels.registry);
             b.light.resize(size_t{36} * 36 * 36);
             b.roof.assign(4096, 64);
         },
         [](Bench& b, u64 runs) { return b.quads >= runs; },
         [](Bench& b) {
             const vf::world::VoxelWorld& w = b.e.voxels.world;
             const vf::IVec3 c{1 + static_cast<int>(b.iteration % 6), 1,
                               1 + static_cast<int>(b.iteration / 6 % 6)};
             const vf::voxel::Brick* around[27];
             for (int i = 0; i < 27; ++i) {
                 const vf::world::Chunk* chunk =
                     w.resolve(w.find_chunk(c + vf::IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1}));
                 const vf::world::ChannelData* d = chunk ? chunk->channel(vf::world::kBlocks) : nullptr;
                 around[i] = d ? d->brick() : nullptr;
             }
             b.quads +=
                 !vf::world::compute_light(around, b.roof.data(), b.traits, &b.light_scratch, b.light.data());
         },
         200, 10},
        {"light.points_64", "light at 64 places: on the ground and in rooms below it, some with a lamp", 1.0,
         [](Bench& b) { // an open plain over 256 rooms of 12 x 4 x 12
             const std::string packs[] = {"examples/content/nature"};
             std::string error;
             vf::world::VoxelState stone = 0, lamp = 0;
             if (!vf::load_voxel_content(b.e, packs) ||
                 !b.e.voxels.registry.find_state("nature:stone", &stone, &error) ||
                 !b.e.voxels.registry.find_state("nature:lamp", &lamp, &error)) {
                 return;
             }
             for (int i = 0; i < 256; ++i) {
                 (void)b.e.voxels.world.create_chunk({i % 8, i / 64, i / 8 % 8});
             }
             vf::world::EditBuffer edits;
             edits.fill({{{0, 0, 0}, {255, 63, 255}}, vf::world::kBlocks, stone});
             for (int i = 0; i < 256; ++i) {
                 const vf::IVec3 p{i % 16 * 16 + 2, 40, i / 16 * 16 + 2};
                 edits.fill({{p, p + vf::IVec3{11, 3, 11}}, vf::world::kBlocks, 0});
                 if (i % 3 == 0) {
                     edits.fill({{p, p}, vf::world::kBlocks, lamp});
                 }
             }
             const vf::world::EditBuffer* list[] = {&edits};
             (void)vf::apply_voxel_edits(b.e, list);
         },
         [](Bench& b, u64 runs) { return b.quads >= runs * 32 * 15; },
         [](Bench& b) {
             vf::world::LightProbe probe(b.e.voxels.world, b.e.voxels.light);
             for (u32 i = 0; i < 64; ++i) {
                 const u32 h = static_cast<u32>(b.iteration * 64 + i) * 0x9E3779B1u;
                 const int x = static_cast<int>(h >> 28) * 16 + 7,
                           z = static_cast<int>(h >> 24 & 15) * 16 + 7;
                 vf::u8 l[4];
                 probe.read({x, i % 2 == 0 ? 64 : 41, z}, l);
                 b.quads += l[0];
             }
         },
         200, 10},
        {"entities.tick_1k", "1000 entities walk and play clips: a whole tick with the search index", 1.0,
         [](Bench& b) { bench_entities(b, 1000); }, [](Bench& b, u64) { return bench_walked(b); },
         [](Bench& b) {
             b.e.events.begin_tick(++b.e.tick);
             vf::begin_entity_tick(b.e);
             b.e.systems.run_phase(b.e, VF_PHASE_POST_TICK, b.e.tick, b.e.dt);
         },
         500, 50},
        {"physics.bodies_300", "300 bodies walk over uneven ground: core:physics", 1.0,
         [](Bench& b) { bench_bodies(b, 300); }, [](Bench& b, u64) { return bench_stand(b); },
         [](Bench& b) {
             b.e.events.begin_tick(++b.e.tick);
             b.e.systems.run_phase(b.e, VF_PHASE_POST_TICK, b.e.tick, b.e.dt);
         },
         500, 50},
        {"particles.tick_2k", "2000 particles fly and bounce off the ground, one thread", 1.0,
         [](Bench& b) {
             bench_bodies(b, 0);
             vf::ParticleDef d;
             d.name = "bench:dust";
             d.count = {250, 250};
             d.life = {30, 30};
             d.gravity = 10;
             d.bounce = 0.9f;
             b.e.particles.defs.emplace(d.name, d);
             std::string error;
             for (int i = 0; i < 8; ++i) {
                 const VfBurst burst{{32, 70, 32}, 0, {}, vf::strings::intern("bench:dust"), 0, 1};
                 (void)vf::throw_burst(b.e, burst, &error);
             }
         },
         [](Bench& b, u64) { return b.e.particles.live.size() == 2000; },
         [](Bench& b) {
             b.e.events.begin_tick(++b.e.tick);
             vf::run_particles(b.e);
         },
         500, 50},
        {"fluids.flood", "a tick of water that floods a plain from many sources, all threads", 3.0,
         [](Bench& b) {
             bench_bodies(b, 0);
             const std::string packs[] = {"examples/content/nature"};
             b.e.voxels.world.clear();
             (void)vf::load_voxel_content(b.e, packs);
             vf::world::VoxelState stone = 0, water = 0;
             std::string error;
             (void)b.e.voxels.registry.find_state("nature:stone", &stone, &error);
             (void)b.e.voxels.registry.find_state("nature:water", &water, &error);
             for (int i = 0; i < 128; ++i) {
                 b.e.voxels.world.create_chunk({i % 8, i / 64, i / 8 % 8});
             }
             vf::world::EditBuffer edits;
             edits.fill({{{0, 0, 0}, {255, 3, 255}}, vf::world::kBlocks, stone});
             const vf::world::EditBuffer* list[] = {&edits};
             (void)vf::apply_voxel_edits(b.e, list);
             b.quads = water;
         },
         [](Bench& b, u64) { return b.e.voxels.fluids.changed() > 10000; },
         [](Bench& b) {
             if (++b.e.tick % 60 == 1) { // all sources on, then all off
                 vf::world::EditBuffer edits;
                 const bool on = b.e.tick % 120 == 1;
                 for (int i = 0; i < 256; ++i) {
                     const vf::world::VoxelEdit edit{{i % 16 * 16 + 8, 4, i / 16 * 16 + 8},
                                                     vf::world::kBlocks,
                                                     on ? static_cast<vf::u32>(b.quads) : 0u};
                     edits.add(&edit, 1);
                 }
                 const vf::world::EditBuffer* list[] = {&edits};
                 (void)vf::apply_voxel_edits(b.e, list);
             }
             vf::run_fluids(b.e);
         },
         600, 60},
        {"life.step", "a tick of 256 chunks with 1024 plants each (8 of them have a beat), all threads", 2.0,
         [](Bench& b) {
             bench_bodies(b, 0);
             const std::string packs[] = {"engine/tests/content/life"};
             b.e.voxels.world.clear();
             (void)vf::load_voxel_content(b.e, packs);
             vf::world::VoxelState dirt = 0, wheat = 0;
             std::string error;
             (void)b.e.voxels.registry.find_state("life:dirt", &dirt, &error);
             (void)b.e.voxels.registry.find_state("life:wheat", &wheat, &error);
             for (int i = 0; i < 256; ++i) {
                 b.e.voxels.world.create_chunk({i % 16, 0, i / 16});
             }
             b.quads = wheat;
             vf::world::EditBuffer edits;
             edits.fill({{{0, 0, 0}, {511, 0, 511}}, vf::world::kBlocks, dirt});
             edits.fill({{{0, 1, 0}, {511, 1, 511}}, vf::world::kBlocks, wheat});
             const vf::world::EditBuffer* list[] = {&edits};
             (void)vf::apply_voxel_edits(b.e, list);
             b.e.voxels.living.life.look_at_all(b.e.voxels.world, b.e.tick);
         },
         [](Bench& b, u64 runs) {
             return b.e.voxels.living.life.beats() >= runs * 6 && b.e.voxels.living.life.changed() > 1000;
         },
         [](Bench& b) {
             ++b.e.tick;
             vf::run_life(b.e);
         },
         500, 50},
        {"creatures.think_200", "a tick of 200 creatures that see, chase and flee, all threads", 2.0,
         [](Bench& b) {
             bench_bodies(b, 0);
             b.e.args.content = {"engine/tests/content/life"};
             std::string error;
             if (!vf::load_voxel_content(b.e, b.e.args.content) || !vf::load_creatures(b.e, &error)) {
                 return;
             }
             const char* kinds[] = {"life:sheep", "life:wolf"};
             for (int i = 0; i < 200; ++i) {
                 (void)vf::spawn_creature(b.e, b.e.creatures.kinds.at(kinds[i % 2]),
                                          {i % 20 * 3 + 2.5, 66, i / 20 * 6 + 2.5}, 0, &error);
             }
         },
         [](Bench& b, u64 runs) { return b.e.creatures.thoughts >= runs * 30; },
         [](Bench& b) {
             b.e.events.begin_tick(++b.e.tick);
             vf::begin_entity_tick(b.e);
             b.e.systems.run_phase(b.e, VF_PHASE_POST_TICK, b.e.tick, b.e.dt);
         },
         500, 50},
        {"weather.light_grid", "where a carried light gets to, 32^3 cells; one or two a frame", 0.5,
         [](Bench& b) { b.quads = 0; }, [](Bench& b, u64 runs) { return b.quads >= runs; },
         [](Bench& b) {
             static const std::vector<vf::u8> open(32 * 32 * 32);
             static std::vector<vf::u8> reach(open.size());
             vf::spread_light(open.data(), 14, reach.data());
             b.quads += reach[16 + 32 * (16 + 32 * 20)] > 0 ? 1 : 0;
         },
         1000, 50},
        {"weather.roofs", "the columns around the eye that are looked at in a frame while it walks", 0.5,
         [](Bench& b) { bench_bodies(b, 0); }, [](Bench& b, u64 runs) { return b.quads >= runs * 100; },
         [](Bench& b) {
             for (int i = 0; i < 256; ++i) {
                 b.quads += vf::roof_of(b.e, i % 64, i / 4, 24, 160) > 23 ? 1 : 0;
             }
         },
         1000, 50},
        {"nav.search_60m", "one way of 60 m over rough ground with 1500 blocks on it", 5.0,
         [](Bench& b) { bench_bodies(b, 0); }, [](Bench& b, u64 runs) { return b.quads >= runs * 50; },
         [](Bench& b) {
             vf::nav::Search s;
             s.start({}, {2.5, 64, 2.5}, {61.5, 64, 61.5}, 0.5f);
             vf::world::Cells cells(b.e.voxels.world, b.e.voxels.registry, b.e.voxels.blocks.collision());
             if (s.run(cells, vf::nav::Search::kMaxNodes) == vf::nav::Found::Path) {
                 b.quads += s.path().size();
             }
         },
         100, 10},
        {"nav.walk_100", "a tick of 100 walkers that get a new goal every second, all threads", 2.0,
         [](Bench& b) {
             bench_bodies(b, 100);
             b.e.world.query_each(b.e.entities.q_transform, [&](const VfEntity* ids, u32 n, void* const*) {
                 b.spawned.insert(b.spawned.end(), ids, ids + n);
             });
             for (const VfEntity id : b.spawned) {
                 VfWalk w{{}, 4, 0.5f, 1.1f, 3, 540, 0, 0, 0};
                 b.e.world.set(id, *b.e.world.component(b.e.entities.walk), &w);
             }
         },
         [](Bench& b, u64) { return b.e.walk.searches > 100; },
         [](Bench& b) {
             ++b.e.tick;
             for (size_t i = b.e.tick % 30; i < b.spawned.size(); i += 30) {
                 const VfWalk* now = static_cast<const VfWalk*>(
                     b.e.world.get(b.spawned[i], *b.e.world.component(b.e.entities.walk)));
                 VfWalk w = *now;
                 const vf::u64 r = (b.e.tick * 31 + i) * 2654435761u;
                 w.goal = {static_cast<double>(r % 60) + 2.5, 64, static_cast<double>(r / 97 % 60) + 2.5};
                 w.on = 1;
                 b.e.world.set(b.spawned[i], *b.e.world.component(b.e.entities.walk), &w);
             }
             b.e.systems.run_phase(b.e, VF_PHASE_POST_TICK, b.e.tick, b.e.dt);
         },
         1000, 60},
        {"audio.mix_64", "10 ms of sound of 64 voices in different places, on the thread of the card", 0.5,
         [](Bench& b) {
             auto clip = std::make_shared<vf::audio::Clip>();
             for (u32 i = 0; i < vf::audio::kRate; ++i) {
                 clip->samples.push_back(static_cast<float>(i % 109) / 500.0f);
             }
             b.e.sounds.mixer.set_listener({{0, 0, 0}, {1, 0, 0}, true});
             b.e.sounds.mixer.set_room({1, 12});
             for (u32 i = 0; i < vf::audio::Mixer::kMaxVoices; ++i) {
                 vf::audio::Voice v;
                 v.clip = clip;
                 v.pos[0] = static_cast<double>(i % 9) - 4;
                 v.pos[2] = static_cast<double>(i / 9) - 4;
                 v.range = 20;
                 v.muffle = 0.5f;
                 v.pitch = 0.9f + static_cast<float>(i) * 0.003f;
                 v.loop = true;
                 b.quads += b.e.sounds.mixer.play(v) != 0;
             }
         },
         [](Bench& b, u64) { return b.quads == 64 && b.e.sounds.mixer.take_peak() > 0.1f; },
         [](Bench& b) {
             float out[960];
             b.e.sounds.mixer.mix(out, 480);
         },
         500, 50},
        {"physics.rays_300", "300 rays of 16 m through blocks and 300 bodies", 1.0,
         [](Bench& b) {
             bench_bodies(b, 300);
             vf::index_entities(b.e);
         },
         [](Bench& b, u64 runs) { return b.quads >= runs * 100; },
         [](Bench& b) {
             for (u32 i = 0; i < 300; ++i) {
                 VfRayQuery q{
                     {static_cast<double>(i % 20) * 3 + 2, 68.5, static_cast<double>(i / 20) * 3 + 2},
                     vf::look_direction(static_cast<float>(i * 37 % 360), -10),
                     16,
                     0,
                     VF_RAY_BLOCKS | VF_RAY_ENTITIES,
                     0};
                 VfRayHit hit;
                 b.quads += vf::cast_ray(b.e, q, &hit);
             }
         },
         200, 20},
        {"entities.near_300", "300 searches, 16 nearest within 16 m among 1000 entities", 1.5,
         [](Bench& b) {
             bench_entities(b, 1000);
             vf::begin_entity_tick(b.e);
         },
         [](Bench& b, u64 runs) { return b.quads >= runs * 300; },
         [](Bench& b) {
             VfNearHit hits[16];
             for (u32 i = 0; i < 300; ++i) {
                 const VfNearQuery q{{static_cast<double>(i % 100), 1, static_cast<double>(i % 77)}, 16, 16};
                 b.quads += b.e.entities.index.near(q, hits, [](VfEntity) { return true; });
             }
         },
         500, 50},
        {"entities.points_300",
         "two points on a bone of each of 300 entities of 13 parts: blades of a battle", 1.0,
         [](Bench& b) {
             bench_entities(b, 300);
             vf::begin_entity_tick(b.e);
         },
         [](Bench& b, u64 runs) { return b.quads == runs * 600; },
         [](Bench& b) {
             const VfStringId bone = vf::strings::intern("b11"); // a deep one
             const auto finder = vf::point_finder(b.e);
             VfDVec3 at;
             for (const VfEntity id : b.spawned) {
                 b.quads += vf::find_point(*finder, {id, bone, {0, 0, 0}}, &at);
                 b.quads += vf::find_point(*finder, {id, bone, {0, 1, 0}}, &at);
             }
         },
         500, 50},
        {"entities.pose_300", "300 entities of 13 parts for the picture: between ticks, poses, shadows", 2.0,
         [](Bench& b) {
             bench_entities(b, 300);
             vf::begin_entity_tick(b.e);
             b.e.view.tick_part = 0.5f;
         },
         [](Bench& b, u64 runs) { return b.quads == runs * 300 * 13; },
         [](Bench& b) {
             vf::render::Scene s;
             s.camera.target = {50, 0, 50};
             s.camera.pitch = 1.5f;
             vf::show_entities(b.e, &s);
             b.quads += s.entities.parts.size();
         },
         500, 50},
        {"entities.looks_300", "the same, everybody with colours of their own (core:variant)", 2.0,
         [](Bench& b) {
             bench_entities(b, 300);
             vf::begin_entity_tick(b.e);
             b.e.view.tick_part = 0.5f;
             const vf::ecs::ComponentEntry& c = *b.e.world.component(b.e.entities.variant);
             u32 i = 0;
             for (const VfEntity id : b.spawned) {
                 VfVariant v{};
                 v.slot[0] = vf::strings::intern(b.e.entities.models.all().front().model.palette[1].name);
                 v.rgb[0] = ++i * 7919;
                 b.e.world.set(id, c, &v);
             }
         },
         [](Bench& b, u64 runs) { return b.quads == runs * 300 * 13; },
         [](Bench& b) {
             vf::render::Scene s;
             s.camera.target = {50, 0, 50};
             s.camera.pitch = 1.5f;
             vf::show_entities(b.e, &s);
             b.quads += s.entities.parts.size();
         },
         500, 50},
        {"entities.sleep_1k", "1000 entities fall asleep with their chunks and wake", 10.0,
         [](Bench& b) {
             bench_entities(b, 1000);
             static const vf::worldgen::Terrain flat;
             std::string error;
             b.e.voxels.streamer.set_generator(&flat, 1, b.e.jobs);
             (void)b.e.voxels.streamer.set_source({"far", {100000, 0, 0}, 0, 0}, &error);
             const vf::ecs::ComponentEntry& number = *b.e.world.component(b.e.entities.persistent);
             for (const VfEntity id : b.spawned) {
                 const VfPersistent none{0};
                 b.e.world.set(id, number, &none);
             }
         },
         [](Bench& b, u64 runs) { return b.e.entities.woken_total == runs * 1000; },
         [](Bench& b) {
             vf::world::VoxelWorld& w = b.e.voxels.world;
             vf::begin_entity_tick(b.e); // nothing is loaded: all sleep
             for (int i = 0; i < 16; ++i) {
                 (void)w.create_chunk({i % 4, 0, i / 4});
             }
             vf::begin_entity_tick(b.e);
             for (int i = 0; i < 16; ++i) {
                 w.remove_chunk(w.find_chunk({i % 4, 0, i / 4}));
             }
         },
         50, 5},
        {"mesh.brick_glass_256", "the same with half of the colours see-through", 0.3,
         [](Bench& b) {
             voxel_volume_256(b.volume);
             b.scratch = std::make_unique<vf::mesh::Scratch>();
             b.mesh = std::make_unique<vf::mesh::BrickMesh>();
             b.glass.assign(1024, 0xAAAAAAAAAAAAAAAAull);
             b.bricks = b.volume.sorted_bricks();
         },
         [](Bench& b, u64 runs) { return !b.bricks.empty() && b.quads >= runs; },
         [](Bench& b) {
             const vf::IVec3 br = b.bricks[b.iteration % b.bricks.size()];
             vf::mesh::gather(b.volume, br, b.scratch.get());
             vf::mesh::mesh_brick(b.scratch.get(), b.mesh.get(), b.glass.data());
             b.quads += b.mesh->quads.size();
         },
         2000, 50},
        {"model.save_256", "encode a 256^3 model to .vfmodel.toml + .vfmodel.bin in memory (zstd level 3)",
         0.0,
         [](Bench& b) {
             vf::model::Document& d = model_256(b);
             b.model_hash = d.model.hash();
         },
         [](Bench& b, u64) {
             vf::model::Model m;
             u32 active = 0;
             std::string error;
             return vf::model::model_from_files(b.text, "bench.vfmodel.toml", b.bin, &m, &active, &error) &&
                    m.hash() == b.model_hash;
         },
         [](Bench& b) {
             const vf::model::Model& m = b.e.models.active()->model;
             b.text = vf::model::model_to_toml(m, 1, "bench.vfmodel.bin");
             b.bin = vf::model::model_to_bin(m);
         },
         10, 1},
    };
}

Result run_case(const Case& c, u32 threads, u32 ticks) {
    Bench b(threads);
    c.setup(b);
    auto once = [&] {
        if (c.step) {
            c.step(b);
            ++b.iteration;
        } else {
            b.tick();
        }
    };
    for (u32 i = 0; i < c.warmup; ++i) { // warm-up: caches, task storage, event buffers
        once();
    }
    const u32 n = c.iterations ? c.iterations : ticks;
    std::vector<double> ms;
    ms.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        const u64 t0 = vf::platform::now_ns();
        once();
        ms.push_back(static_cast<double>(vf::platform::now_ns() - t0) / 1e6);
        if (c.settle) {
            c.settle(b);
        }
    }
    std::vector<double> sorted = ms;
    std::sort(sorted.begin(), sorted.end());
    Result r;
    r.name = c.name;
    for (double v : ms) {
        r.mean += v;
    }
    r.mean /= static_cast<double>(ms.size());
    r.p50 = sorted[sorted.size() / 2];
    r.p99 = sorted[static_cast<size_t>(0.99 * static_cast<double>(sorted.size() - 1) + 0.5)];
    r.max = sorted.back();
    r.budget = c.budget_ms;
    r.over_budget = c.budget_ms > 0 && r.mean > c.budget_ms;
    r.verified = c.verify(b, c.warmup + static_cast<u64>(n));
    return r;
}

bool read_file(const std::string& path, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    *out = ss.str();
    return true;
}

// Baseline file: {"cases": [{"name": "...", "p50_ms": 1.23}, ...]}. The median is compared: it is
// far less noisy than the mean on a desktop machine.
double baseline_p50(yyjson_val* root, const std::string& name) {
    yyjson_val* arr = yyjson_obj_get(root, "cases");
    size_t idx, max;
    yyjson_val* c;
    yyjson_arr_foreach(arr, idx, max, c) {
        yyjson_val* n = yyjson_obj_get(c, "name");
        yyjson_val* m = yyjson_obj_get(c, "p50_ms");
        if (n && m && yyjson_is_str(n) && name == yyjson_get_str(n) && yyjson_is_num(m)) {
            return yyjson_get_num(m);
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string filter, out_path, baseline_path;
    u32 ticks = 500;
    u32 threads = vf::jobs::Pool::default_thread_count();
    bool update_baseline = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "vf_bench: %s requires a value\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--filter") {
            filter = value();
        } else if (a == "--ticks") {
            ticks = static_cast<u32>(std::max(10, std::atoi(value().c_str())));
        } else if (a == "--threads") {
            threads = static_cast<u32>(std::clamp(std::atoi(value().c_str()), 1, 64));
        } else if (a == "--out") {
            out_path = value();
        } else if (a == "--baseline") {
            baseline_path = value();
        } else if (a == "--update-baseline") {
            update_baseline = true;
        } else {
            std::fprintf(stderr, "usage: vf_bench [--filter s] [--ticks N] [--threads N] [--out f.json] "
                                 "[--baseline f.json] [--update-baseline]\n");
            return 2;
        }
    }

    yyjson_doc* base_doc = nullptr;
    std::string base_text;
    if (!baseline_path.empty() && !update_baseline && read_file(baseline_path, &base_text)) {
        base_doc = yyjson_read(base_text.data(), base_text.size(), 0);
    }

    std::printf("vf_bench: %u threads, %u ticks per case (after 50 warm-up ticks)\n", threads, ticks);
    std::printf("%-22s %9s %9s %9s %9s %9s  %s\n", "case", "mean ms", "p50", "p99", "max", "budget",
                "status");
    std::vector<Result> results;
    bool ok = true;
    for (const Case& c : cases()) {
        if (!filter.empty() && std::string(c.name).find(filter) == std::string::npos) {
            continue;
        }
        Result r = run_case(c, threads, ticks);
        if (base_doc) {
            r.baseline = baseline_p50(yyjson_doc_get_root(base_doc), r.name);
            // A suspected regression is measured twice more; the best median counts (noise only
            // ever makes a run slower).
            for (int retry = 0; retry < 2 && r.baseline > 0 && r.p50 > r.baseline * 1.10; ++retry) {
                Result again = run_case(c, threads, ticks);
                if (again.p50 < r.p50) {
                    r = again;
                }
                r.baseline = baseline_p50(yyjson_doc_get_root(base_doc), r.name);
            }
            r.regression = r.baseline > 0 && r.p50 > r.baseline * 1.10;
        }
        std::string status = !r.verified     ? "WRONG RESULT"
                             : r.over_budget ? "OVER BUDGET"
                             : r.regression  ? "REGRESSION"
                                             : "ok";
        if (r.baseline > 0) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), " (baseline p50 %.3f, %+.0f%%)", r.baseline,
                          (r.p50 / r.baseline - 1.0) * 100.0);
            status += buf;
        }
        char budget[16] = "-";
        if (r.budget > 0) {
            std::snprintf(budget, sizeof(budget), "%.2f", r.budget);
        }
        std::printf("%-22s %9.3f %9.3f %9.3f %9.3f %9s  %s\n", r.name.c_str(), r.mean, r.p50, r.p99, r.max,
                    budget, status.c_str());
        std::printf("  %s\n", c.what);
        ok &= r.verified && !r.over_budget && !r.regression;
        results.push_back(r);
    }
    if (base_doc) {
        yyjson_doc_free(base_doc);
    }

    vf::JsonWriter w;
    w.begin_object();
    w.key("threads");
    w.u64(threads);
    w.key("ticks");
    w.u64(ticks);
    w.key("cases");
    w.begin_array();
    for (const Result& r : results) {
        w.begin_object();
        w.key("name");
        w.string(r.name);
        w.key("mean_ms");
        w.f64(r.mean);
        w.key("p50_ms");
        w.f64(r.p50);
        w.key("p99_ms");
        w.f64(r.p99);
        w.key("max_ms");
        w.f64(r.max);
        if (r.budget > 0) {
            w.key("budget_ms");
            w.f64(r.budget);
        }
        w.key("pass");
        w.boolean(r.verified && !r.over_budget && !r.regression);
        w.end_object();
    }
    w.end_array();
    w.end_object();
    auto write = [&](const std::string& path) {
        std::ofstream f(path, std::ios::binary);
        f << w.str() << "\n";
        return static_cast<bool>(f);
    };
    if (!out_path.empty() && !write(out_path)) {
        std::fprintf(stderr, "vf_bench: cannot write %s\n", out_path.c_str());
        return 1;
    }
    if (update_baseline && !baseline_path.empty()) {
        if (!write(baseline_path)) {
            std::fprintf(stderr, "vf_bench: cannot write %s\n", baseline_path.c_str());
            return 1;
        }
        std::printf("baseline written: %s\n", baseline_path.c_str());
    }
    return ok ? 0 : 1;
}
