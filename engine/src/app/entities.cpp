#include "app/entities.h"

#include "api/engine_api.h"
#include "app/engine.h"
#include "app/physics.h"
#include "core/assert.h"
#include "core/log.h"
#include "core/profiler.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace vf {
namespace {

constexpr VfStr str(std::string_view s) {
    return VfStr{s.data(), s.size()};
}

constexpr f32 kOne = 1.0f, kFade = 0.2f;
constexpr f32 kWidth = 0.6f, kHeight = 1.8f, kStep = 0.6f, kGravity = 24.0f, kClimb = 3.0f, kEye = 1.6f;
constexpr f32 kWalkSpeed = 3.0f, kNear = 0.5f, kJump = 1.1f, kDrop = 3.0f, kTurn = 540.0f;
constexpr u32 kOn = 1;

VfFieldDesc field(const char* name, u32 type, usize offset, const char* doc, const void* def = nullptr) {
    VfFieldDesc f{};
    f.name = str(name);
    f.type = type;
    f.offset = static_cast<u32>(offset);
    f.array_len = 1;
    f.doc = str(doc);
    f.default_value = def;
    return f;
}

struct Previous { // core:previous: where the entity was at the start of the tick
    VfDVec3 pos;
    VfVec3 rot;
    f32 scale;
};
static_assert(sizeof(Previous) == sizeof(VfTransform));

VfTypeDesc describe(const char* name, usize size, usize align, u32 flags,
                    const std::vector<VfFieldDesc>& fields, const char* doc) {
    VfTypeDesc d{};
    d.struct_size = sizeof(VfTypeDesc);
    d.name = str(name);
    d.version = 1;
    d.size = static_cast<u32>(size);
    d.align = static_cast<u32>(align);
    d.flags = flags;
    d.fields = fields.data();
    d.field_count = static_cast<u32>(fields.size());
    d.doc = str(doc);
    return d;
}

f32 wrap_degrees(f32 a) {
    return a >= -360.0f && a <= 360.0f ? a : std::fmod(a, 360.0f);
}

VfResult move_system(VfSystemCtx*, const VfIter* it, void*) {
    auto* t = static_cast<VfTransform*>(it->columns[0]);
    const auto* v = static_cast<const VfVelocity*>(it->columns[1]);
    for (u32 i = 0; i < it->count; ++i) {
        t[i].pos.x += static_cast<f64>(v[i].linear.x * it->dt);
        t[i].pos.y += static_cast<f64>(v[i].linear.y * it->dt);
        t[i].pos.z += static_cast<f64>(v[i].linear.z * it->dt);
        t[i].rot.y = wrap_degrees(t[i].rot.y + v[i].turn * it->dt);
    }
    return VF_OK;
}

VfResult animate_system(VfSystemCtx* ctx, const VfIter* it, void*) {
    const EntityRuntime& r = ctx->engine->entities;
    const auto* models = static_cast<const VfModelRef*>(it->columns[0]);
    auto* anims = static_cast<VfAnim*>(it->columns[1]);
    VfClipEvent batch[64];
    u32 n = 0;
    VfResult result = VF_OK;
    const auto flush = [&] {
        if (n != 0) {
            const VfResult sent = api::engine_api()->events_send(ctx, r.clip_event, batch, n);
            result = sent == VF_OK ? result : sent;
            n = 0;
        }
    };
    VfStringId last = 0;
    const entity::EntityModel* m = nullptr;
    for (u32 i = 0; i < it->count; ++i) {
        if (models[i].model != last) {
            last = models[i].model;
            m = r.models.find(last);
        }
        entity::advance(anims[i], m, it->dt, [&](VfStringId name) {
            batch[n++] = {it->entities[i], name, anims[i].playing};
            if (n == std::size(batch)) {
                flush();
            }
        });
    }
    flush();
    return result;
}

// The second clip, and the turn of the last two ticks for the picture.
VfResult animate_over_system(VfSystemCtx* ctx, const VfIter* it, void* user) {
    static_assert(offsetof(VfAnimOver, finished) == offsetof(VfAnim, finished) &&
                  offsetof(VfAnimOver, bone) == sizeof(VfAnim));
    auto* overs = static_cast<VfAnimOver*>(it->columns[1]);
    VfAnim batch[64];
    for (u32 begin = 0; begin < it->count; begin += static_cast<u32>(std::size(batch))) {
        const u32 n = std::min(it->count - begin, static_cast<u32>(std::size(batch)));
        bool fresh[64];
        for (u32 i = 0; i < n; ++i) {
            VfAnimOver& o = overs[begin + i];
            std::memcpy(&batch[i], &o, sizeof(VfAnim));
            // Unlike a body that has just come it fades in the first time too.
            fresh[i] = o.playing == 0 && o.from == 0 && o.clip != 0 && o.fade > 0;
            o.turned_before = o.turned;
            o.turned = o.turn;
        }
        VfIter part = *it;
        void* columns[2] = {static_cast<VfModelRef*>(it->columns[0]) + begin, batch};
        part.columns = columns;
        part.entities = it->entities + begin;
        part.count = n;
        if (const VfResult r = animate_system(ctx, &part, user); r != VF_OK) {
            return r;
        }
        for (u32 i = 0; i < n; ++i) {
            batch[i].blend = fresh[i] ? 0.0f : batch[i].blend;
            std::memcpy(&overs[begin + i], &batch[i], sizeof(VfAnim));
        }
    }
    return VF_OK;
}

void add_system(VfEngine& e, const char* name, const std::vector<VfTermDesc>& terms, VfSystemFn fn,
                u32 flags = 0) {
    VfSystemDesc d{};
    d.struct_size = sizeof(VfSystemDesc);
    d.name = str(name);
    d.phase = VF_PHASE_POST_TICK;
    d.flags = flags;
    d.terms = terms.data();
    d.term_count = static_cast<u32>(terms.size());
    d.fn = fn;
    std::string error;
    VF_VERIFY(e.systems.add(d, kOwnerEngine, e.world, e.resources, nullptr, &error) == VF_OK,
              "an engine system was rejected");
}

// The entity that carries `id` in the end: an item in a hand of somebody on a cart. 0: a dead holder.
VfEntity holder_of(const VfEngine& e, VfEntity id) {
    const ecs::ComponentEntry& attach = *e.world.component(e.entities.attach);
    for (int depth = 0; depth < 8; ++depth) {
        if (!e.world.alive(id)) {
            return 0;
        }
        const auto* a = static_cast<const VfAttach*>(e.world.get(id, attach));
        if (!a || !e.world.alive(a->to)) {
            return id;
        }
        id = a->to;
    }
    return id;
}

void follow_holders(VfEngine& e) {
    EntityRuntime& r = e.entities;
    const ecs::ComponentEntry& transform = *e.world.component(r.transform);
    e.world.query_each(r.q_attached, [&](const VfEntity* ids, u32 count, void* const* columns) {
        auto* t = static_cast<VfTransform*>(columns[0]);
        for (u32 i = 0; i < count; ++i) {
            const VfEntity holder = holder_of(e, ids[i]);
            if (holder == ids[i] || holder == 0) {
                continue;
            }
            if (const auto* h = static_cast<const VfTransform*>(e.world.get(holder, transform))) {
                t[i].pos = h->pos;
                t[i].rot = h->rot;
            }
        }
    });
}

// `assign`: new entities get their number. Queries must not do that: they change nothing.
void give_numbers(VfEngine& e, bool assign = true) {
    EntityRuntime& r = e.entities;
    r.list.clear();
    u64 seen = 0xcbf29ce484222325ull, most = 0;
    const auto look = [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* p = static_cast<const VfPersistent*>(columns[0]);
        for (u32 i = 0; i < count; ++i) {
            if (assign && p[i].number == 0) {
                r.list.push_back(ids[i]);
            }
            most = std::max(most, p[i].number);
            seen = (seen ^ ids[i]) * 0x100000001b3ull;
            seen = (seen ^ p[i].number) * 0x100000001b3ull;
        }
    };
    e.world.query_each(r.q_numbers, look);
    if (assign && most != ~u64{0}) {
        r.next_number = std::max(r.next_number, most + 1);
    }
    if (!r.list.empty()) {
        std::sort(r.list.begin(), r.list.end());
        const ecs::ComponentEntry& c = *e.world.component(r.persistent);
        for (const VfEntity id : r.list) {
            const VfPersistent p{r.next_number++};
            e.world.set(id, c, &p);
        }
        seen = 0; // look again
    } else if (seen == r.numbers_seen) {
        return;
    }
    r.numbers.clear();
    e.world.query_each(r.q_numbers, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* p = static_cast<const VfPersistent*>(columns[0]);
        for (u32 i = 0; i < count; ++i) {
            r.numbers.emplace_back(p[i].number, ids[i]);
        }
    });
    std::sort(r.numbers.begin(), r.numbers.end());
    r.numbers_seen = seen;
}

void wake_arrived(VfEngine& e, bool all) {
    EntityRuntime& r = e.entities;
    if (r.sleep.count() == 0) {
        return;
    }
    if (all) {
        r.arrivals = r.sleep.chunks();
    }
    r.woken.clear();
    for (const u64 key : r.arrivals) {
        if (r.sleep.in_chunk(key) && e.voxels.world.find_chunk(voxel::brick_from_key(key)).valid()) {
            r.sleep.wake(e.world, key, &r.woken);
        }
    }
    if (r.woken.empty()) {
        return;
    }
    r.woken_total += r.woken.size();
    give_numbers(e); // the woken ones can be found now
    const entity::References refs = entity_references(e);
    e.events.begin_merge(e.tick);
    for (const entity::SleepStore::Woken& w : r.woken) {
        entity::SleepStore::resolve(e.world, w.id, refs);
        const VfWoke ev{w.id, w.since != 0 && w.since < e.tick ? e.tick - w.since : 0};
        (void)e.events.append(*e.events.get(e.voxels.living.woke), &ev, 1);
    }
    e.events.end_merge();
}

void keep_previous(VfEngine& e) {
    EntityRuntime& r = e.entities;
    e.world.query_each(r.q_moved, [](const VfEntity*, u32 count, void* const* columns) {
        std::copy_n(static_cast<const u8*>(columns[0]), usize{count} * sizeof(VfTransform),
                    static_cast<u8*>(columns[1]));
    });
    r.list.clear();
    std::vector<VfTransform> values;
    e.world.query_each(r.q_new, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* t = static_cast<const VfTransform*>(columns[0]);
        r.list.insert(r.list.end(), ids, ids + count);
        values.insert(values.end(), t, t + count);
    });
    const ecs::ComponentEntry& previous = *e.world.component(r.previous);
    for (usize i = 0; i < r.list.size(); ++i) {
        e.world.set(r.list[i], previous, &values[i]);
    }
}

void build_index(VfEngine& e) {
    EntityRuntime& r = e.entities;
    r.index.clear();
    e.world.query_each(r.q_transform, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* t = static_cast<const VfTransform*>(columns[0]);
        const auto* b = static_cast<const VfBody*>(columns[1]);
        for (u32 i = 0; i < count; ++i) {
            r.index.add(ids[i], t[i].pos, b ? b[i].width : 0.0f, b ? b[i].height : 0.0f);
        }
    });
    r.index.build();
}

void leave_unloaded(VfEngine& e) {
    EntityRuntime& r = e.entities;
    // Without a terrain or sources of interest nothing would load the chunk again.
    if (!e.voxels.streamer.terrain() || e.voxels.streamer.sources().empty()) {
        return;
    }
    const ecs::ComponentEntry& awake = *e.world.component(r.awake);
    const ecs::ComponentEntry& persistent = *e.world.component(r.persistent);
    struct Leaving {
        u64 number;
        VfEntity id;
        IVec3 chunk;
    };
    std::vector<Leaving> leaving;
    for (const entity::SpatialIndex::Cell& c : r.index.cells()) {
        if (e.voxels.world.find_chunk(c.chunk).valid() || !e.voxels.world.chunk_in_world(c.chunk)) {
            continue; // above and below the world nothing is ever loaded
        }
        for (u32 i = c.begin; i < c.begin + c.count; ++i) {
            const VfEntity id = r.index.items()[i].entity, holder = holder_of(e, id);
            if (e.world.has(id, awake) || (holder != 0 && e.world.has(holder, awake))) {
                continue;
            }
            const auto* p = static_cast<const VfPersistent*>(e.world.get(id, persistent));
            leaving.push_back({p ? p->number : 0, id, c.chunk});
        }
    }
    std::sort(leaving.begin(), leaving.end(), [](const Leaving& a, const Leaving& b) {
        return a.number != b.number ? a.number < b.number : a.id < b.id;
    });
    const entity::References refs = entity_references(e);
    for (const Leaving& l : leaving) { // all are stored before the first one dies: they may be linked
        if (l.number != 0) {
            r.sleep.put(e.world, l.id, l.number, l.chunk, refs, e.tick);
            ++r.slept_total;
        } else {
            ++r.gone_total;
        }
    }
    for (const Leaving& l : leaving) {
        e.world.destroy(l.id);
    }
}

} // namespace

void register_creature_types(VfEngine& e) {
    EntityRuntime& r = e.entities;
    CreatureRuntime& c = e.creatures;
    std::string error;
    const std::vector<VfFieldDesc> mind = {
        field("target", VF_FIELD_ENTITY, offsetof(VfMind, target), "engine: whom it is about"),
        field("known", VF_FIELD_DVEC3, offsetof(VfMind, known), "engine: where it noticed the target last"),
        field("home", VF_FIELD_DVEC3, offsetof(VfMind, home), "wanders around it"),
        field("dice", VF_FIELD_U64, offsetof(VfMind, dice), "engine"),
        field("kind", VF_FIELD_STRING_ID, offsetof(VfMind, kind), "pack:name, see creature.list"),
        field("doing", VF_FIELD_STRING_ID, offsetof(VfMind, doing), "engine: the rule it follows"),
        field("since", VF_FIELD_F32, offsetof(VfMind, since),
              "engine: seconds since it noticed the target; below 0: never"),
        field("scared", VF_FIELD_F32, offsetof(VfMind, scared), "seconds it still is"),
        field("time", VF_FIELD_F32, offsetof(VfMind, time), "engine: seconds it does this"),
        field("wait", VF_FIELD_F32, offsetof(VfMind, wait), "engine"),
        field("think", VF_FIELD_U32, offsetof(VfMind, think), "engine: ticks to its next thought"),
        field("flags", VF_FIELD_U32, offsetof(VfMind, flags),
              "engine: 2 sees the target, 4 hears it, 8 is as close as it wants; the game sets 256: off")};
    const std::vector<VfFieldDesc> side = {
        field("side", VF_FIELD_STRING_ID, offsetof(VfSide, side), "the name that the rules of creatures use"),
        field("visible", VF_FIELD_F32, offsetof(VfSide, visible), "times the distance it is seen from",
              &kOne),
        field("loud", VF_FIELD_F32, offsetof(VfSide, loud),
              "times the distance its steps are heard from; 0: sneaks", &kOne)};
    VF_VERIFY(e.world.register_component(
                  describe(VF_COMPONENT_MIND, sizeof(VfMind), alignof(VfMind), 0, mind,
                           "What a creature has in mind (<pack>/creatures). Needs core:walk, core:body and "
                           "core:velocity."),
                  &c.mind, &error) == VF_OK &&
                  e.world.register_component(describe(VF_COMPONENT_SIDE, sizeof(VfSide), alignof(VfSide), 0,
                                                      side, "Creatures can notice this entity."),
                                             &c.side, &error) == VF_OK,
              "a component of the creatures was rejected");
    const std::vector<VfFieldDesc> noise = {
        field("pos", VF_FIELD_DVEC3, offsetof(VfNoise, pos), "metres"),
        field("who", VF_FIELD_ENTITY, offsetof(VfNoise, who), "who made it; needs a core:side"),
        field("loud", VF_FIELD_F32, offsetof(VfNoise, loud), "heard so many metres away")};
    const std::vector<VfFieldDesc> scare = {
        field("who", VF_FIELD_ENTITY, offsetof(VfScare, who), "the creature"),
        field("from", VF_FIELD_ENTITY, offsetof(VfScare, from), "who did it, or 0"),
        field("seconds", VF_FIELD_F32, offsetof(VfScare, seconds), "")};
    const std::vector<VfFieldDesc> spawned = {
        field("who", VF_FIELD_ENTITY, offsetof(VfSpawned, who), ""),
        field("kind", VF_FIELD_STRING_ID, offsetof(VfSpawned, kind), "pack:name"),
        field("natural", VF_FIELD_U32, offsetof(VfSpawned, natural),
              "1: by the rules of spawn, 0: creature.spawn")};
    VF_VERIFY(e.events.add(describe(VF_EVENT_NOISE, sizeof(VfNoise), alignof(VfNoise), 0, noise,
                                    "Creatures that care for the side of 'who' hear it."),
                           1024, &c.noise, &error) == VF_OK &&
                  e.events.add(describe(VF_EVENT_SCARE, sizeof(VfScare), alignof(VfScare), 0, scare,
                                        "A creature was hit: its rules with scared = true hold for a while."),
                               1024, &c.scare, &error) == VF_OK &&
                  e.events.add(describe(VF_EVENT_SPAWNED, sizeof(VfSpawned), alignof(VfSpawned), 0, spawned,
                                        "A creature has appeared."),
                               1024, &c.spawned, &error) == VF_OK,
              "an event of the creatures was rejected");
    const auto query = [&](std::initializer_list<ecs::QueryTerm> terms) {
        const u32 q = e.world.query_create(terms.begin(), static_cast<u32>(terms.size()), &error);
        VF_VERIFY(q != 0, "a query of the creatures was rejected");
        return q;
    };
    c.q_minds = query({{c.mind, VF_ACCESS_WRITE},
                       {r.walk, VF_ACCESS_WRITE},
                       {r.transform, VF_ACCESS_READ},
                       {r.velocity, VF_ACCESS_WRITE},
                       {r.body, VF_ACCESS_READ},
                       {r.anim, VF_ACCESS_OPTIONAL_WRITE}});
    c.q_sides = query({{c.side, VF_ACCESS_READ},
                       {r.transform, VF_ACCESS_READ},
                       {r.body, VF_ACCESS_OPTIONAL_READ},
                       {r.velocity, VF_ACCESS_OPTIONAL_READ}});
    c.q_awake = query({{r.transform, VF_ACCESS_READ}, {r.awake, VF_ACCESS_WITH}});
}

void register_entity_types(VfEngine& e) {
    EntityRuntime& r = e.entities;
    const auto add = [&](const VfTypeDesc& d, VfComponentId* id) {
        std::string error;
        VF_VERIFY(e.world.register_component(d, id, &error) == VF_OK, "an engine component was rejected");
    };
    const std::vector<VfFieldDesc> place = {
        field("pos", VF_FIELD_DVEC3, offsetof(VfTransform, pos),
              "metres (1 voxel = 1 m); the origin of the model: feet, in the middle"),
        field("rot", VF_FIELD_VEC3, offsetof(VfTransform, rot),
              "degrees about X, then Y, then Z; y = 0 looks to +Z, 90 to +X"),
        field("scale", VF_FIELD_F32, offsetof(VfTransform, scale), "", &kOne)};
    add(describe(VF_COMPONENT_TRANSFORM, sizeof(VfTransform), alignof(VfTransform), 0, place,
                 "Where an entity stands. The picture moves smoothly between the ticks."),
        &r.transform);
    add(describe("core:previous", sizeof(Previous), alignof(Previous), VF_TYPE_FLAG_NO_SAVE, place,
                 "The transform at the start of the tick, for a smooth picture. Kept by the engine."),
        &r.previous);
    const std::vector<VfFieldDesc> velocity = {
        field("linear", VF_FIELD_VEC3, offsetof(VfVelocity, linear), "metres per second, world axes"),
        field("turn", VF_FIELD_F32, offsetof(VfVelocity, turn), "degrees per second about Y")};
    add(describe(
            VF_COMPONENT_VELOCITY, sizeof(VfVelocity), alignof(VfVelocity), 0, velocity,
            "Moves the transform every tick: through everything, or along what it meets with a core:body."),
        &r.velocity);
    const std::vector<VfFieldDesc> model = {
        field("model", VF_FIELD_STRING_ID, offsetof(VfModelRef, model), "pack:name, see entity.models")};
    add(describe(VF_COMPONENT_MODEL, sizeof(VfModelRef), alignof(VfModelRef), 0, model,
                 "The voxel model that is drawn."),
        &r.model);
    std::vector<VfFieldDesc> variant = {
        field("show", VF_FIELD_STRING_ID, offsetof(VfVariant, show),
              "options of parts, \"hair/braids\"; see entity.models"),
        field("slot", VF_FIELD_STRING_ID, offsetof(VfVariant, slot),
              "colours of the palette to replace, \"hair\": its shades follow"),
        field("rgb", VF_FIELD_U32, offsetof(VfVariant, rgb), "0xRRGGBB, by the index of slot")};
    variant[0].array_len = VF_VARIANT_SHOW;
    variant[1].array_len = variant[2].array_len = VF_VARIANT_TINTS;
    add(describe(VF_COMPONENT_VARIANT, sizeof(VfVariant), alignof(VfVariant), 0, variant,
                 "Which parts and colours of its model the entity shows. Without it: the model as in its "
                 "file."),
        &r.variant);
    const std::vector<VfFieldDesc> anim = {
        field("clip", VF_FIELD_STRING_ID, offsetof(VfAnim, clip), "wanted clip; empty: the model at rest"),
        field("speed", VF_FIELD_F32, offsetof(VfAnim, speed), "", &kOne),
        field("fade", VF_FIELD_F32, offsetof(VfAnim, fade), "seconds from the old clip to the new one",
              &kFade),
        field("restart", VF_FIELD_U32, offsetof(VfAnim, restart), "1: start the clip again"),
        field("playing", VF_FIELD_STRING_ID, offsetof(VfAnim, playing), "engine: the clip that plays"),
        field("time", VF_FIELD_F32, offsetof(VfAnim, time), "engine: seconds since its start"),
        field("from", VF_FIELD_STRING_ID, offsetof(VfAnim, from), "engine: the clip that fades out"),
        field("from_time", VF_FIELD_F32, offsetof(VfAnim, from_time), "engine"),
        field("blend", VF_FIELD_F32, offsetof(VfAnim, blend), "engine: 0..1, share of the playing clip",
              &kOne),
        field("finished", VF_FIELD_U32, offsetof(VfAnim, finished),
              "engine: 1 when a clip that plays once has ended")};
    add(describe(VF_COMPONENT_ANIM, sizeof(VfAnim), alignof(VfAnim), 0, anim,
                 "Plays clips of the model; events of the clip come as core:clip_event."),
        &r.anim);
    std::vector<VfFieldDesc> over = anim;
    over.push_back(field("bone", VF_FIELD_STRING_ID, offsetof(VfAnimOver, bone), "the one that turn turns"));
    over.push_back(field("turn", VF_FIELD_VEC3, offsetof(VfAnimOver, turn), "degrees added to that bone"));
    over.push_back(field("turned", VF_FIELD_VEC3, offsetof(VfAnimOver, turned), "engine"));
    over.push_back(field("turned_before", VF_FIELD_VEC3, offsetof(VfAnimOver, turned_before), "engine"));
    add(describe(VF_COMPONENT_ANIM_OVER, sizeof(VfAnimOver), alignof(VfAnimOver), 0, over,
                 "A second clip over that of core:anim: a blow while the legs run on. Only what the clip has "
                 "keys for is taken from it; an empty clip fades out."),
        &r.anim_over);
    const std::vector<VfFieldDesc> attach = {
        field("to", VF_FIELD_ENTITY, offsetof(VfAttach, to), "the holder"),
        field("bone", VF_FIELD_STRING_ID, offsetof(VfAttach, bone),
              "drawn at its end; empty: the origin of the holder"),
        field("offset", VF_FIELD_VEC3, offsetof(VfAttach, offset), "metres, axes of the bone"),
        field("rot", VF_FIELD_VEC3, offsetof(VfAttach, rot), "degrees"),
        field("scale", VF_FIELD_F32, offsetof(VfAttach, scale), "", &kOne)};
    add(describe(VF_COMPONENT_ATTACH, sizeof(VfAttach), alignof(VfAttach), 0, attach,
                 "Held by another entity: an item in a hand."),
        &r.attach);
    const std::vector<VfFieldDesc> persistent = {
        field("number", VF_FIELD_U64, 0, "0: the engine gives one at the start of the next tick")};
    add(describe(VF_COMPONENT_PERSISTENT, sizeof(VfPersistent), alignof(VfPersistent), 0, persistent,
                 "Part of the world: has a number for life, sleeps while its chunk is not loaded. "
                 "Entities without it are gone with their chunk."),
        &r.persistent);
    add(describe(VF_COMPONENT_AWAKE, 0, 1, VF_TYPE_FLAG_TAG, {},
                 "Never sleeps and never goes with its chunk (the hero)."),
        &r.awake);

    const std::vector<VfFieldDesc> body = {
        field("width", VF_FIELD_F32, offsetof(VfBody, width), "metres", &kWidth),
        field("height", VF_FIELD_F32, offsetof(VfBody, height), "metres", &kHeight),
        field("step", VF_FIELD_F32, offsetof(VfBody, step), "height it walks up without a jump", &kStep),
        field("gravity", VF_FIELD_F32, offsetof(VfBody, gravity), "metres per second squared", &kGravity),
        field("climb", VF_FIELD_F32, offsetof(VfBody, climb),
              "fastest way down at a ladder, m/s; 0: does not climb", &kClimb),
        field(
            "flags", VF_FIELD_U32, offsetof(VfBody, flags),
            "engine: 1 ground, 2 wall, 4 ceiling, 8 at a ladder, 16 in a fluid, 32 its chunk is not loaded; "
            "the game sets 256: does not walk off an edge"),
        field("landed", VF_FIELD_F32, offsetof(VfBody, landed),
              "engine: speed it hit the ground with in this tick")};
    add(describe(VF_COMPONENT_BODY, sizeof(VfBody), alignof(VfBody), 0, body,
                 "An upright box that collides with voxels: gravity, sliding along walls, steps, ladders. "
                 "Needs core:transform and core:velocity."),
        &r.body);
    const std::vector<VfFieldDesc> look = {
        field("yaw", VF_FIELD_F32, offsetof(VfLook, yaw), "degrees, 0 looks to +Z, 90 to +X"),
        field("pitch", VF_FIELD_F32, offsetof(VfLook, pitch), "degrees, up is positive"),
        field("eye", VF_FIELD_F32, offsetof(VfLook, eye), "metres above the feet", &kEye)};
    add(describe(VF_COMPONENT_LOOK, sizeof(VfLook), alignof(VfLook), 0, look,
                 "Where somebody looks: for view.world follow and physics.raycast."),
        &r.look);
    const std::vector<VfFieldDesc> view_model = {
        field("of", VF_FIELD_ENTITY, offsetof(VfViewModel, of), "whose eyes the camera must look out of")};
    add(describe(VF_COMPONENT_VIEW_MODEL, sizeof(VfViewModel), alignof(VfViewModel), 0, view_model,
                 "Hands of the first person: core:model drawn at the eye while view.world follows `of` from "
                 "within."),
        &r.view_model);
    const std::vector<VfFieldDesc> mark = {
        field("voxel", VF_FIELD_IVEC3, offsetof(VfMark, voxel), ""),
        field("on", VF_FIELD_U32, offsetof(VfMark, on), "0: nothing is marked"),
        field("cracks", VF_FIELD_F32, offsetof(VfMark, cracks), "0: none, 1: about to break")};
    add(describe(VF_COMPONENT_MARK, sizeof(VfMark), alignof(VfMark), 0, mark,
                 "A block with a frame and cracks, shown while view.world follows this entity."),
        &r.mark);

    const std::vector<VfFieldDesc> walk = {
        field("goal", VF_FIELD_DVEC3, offsetof(VfWalk, goal), "metres: where the feet shall stand"),
        field("speed", VF_FIELD_F32, offsetof(VfWalk, speed), "metres per second", &kWalkSpeed),
        field("near", VF_FIELD_F32, offsetof(VfWalk, near), "arrived so close to the goal, metres", &kNear),
        field("jump", VF_FIELD_F32, offsetof(VfWalk, jump), "jumps up so high, up to 1.25; 0: does not jump",
              &kJump),
        field("drop", VF_FIELD_F32, offsetof(VfWalk, drop), "goes down an edge so high", &kDrop),
        field("turn", VF_FIELD_F32, offsetof(VfWalk, turn),
              "degrees per second towards its way; 0: the game turns it", &kTurn),
        field("on", VF_FIELD_U32, offsetof(VfWalk, on), "0: stands still", &kOn),
        field("state", VF_FIELD_U32, offsetof(VfWalk, state),
              "engine: 0 idle, 1 searching, 2 walking, 3 arrived, 4 no way")};
    add(describe(
            VF_COMPONENT_WALK, sizeof(VfWalk), alignof(VfWalk), 0, walk,
            "Finds a way to the goal over the blocks and goes it. Needs core:body and core:velocity. See "
            "nav.status."),
        &r.walk);
    const std::vector<VfFieldDesc> emitter = {
        field("sound", VF_FIELD_STRING_ID, offsetof(VfEmitter, sound), "a loop, see audio.list"),
        field("volume", VF_FIELD_F32, offsetof(VfEmitter, volume), "0: silent", &kOne),
        field("pitch", VF_FIELD_F32, offsetof(VfEmitter, pitch), "", &kOne)};
    add(describe(VF_COMPONENT_EMITTER, sizeof(VfEmitter), alignof(VfEmitter), 0, emitter,
                 "A loop that plays while the entity has it: a fire, the wind, music."),
        &r.emitter);
    const std::vector<VfFieldDesc> particles = {
        field("particles", VF_FIELD_STRING_ID, offsetof(VfParticles, particles), "see particles.list"),
        field("amount", VF_FIELD_F32, offsetof(VfParticles, amount), "times the rate of the pack; 0: none",
              &kOne),
        field("offset", VF_FIELD_VEC3, offsetof(VfParticles, offset), "metres from the entity"),
        field("state", VF_FIELD_U32, offsetof(VfParticles, state), "the block whose pieces fly")};
    add(describe(VF_COMPONENT_PARTICLES, sizeof(VfParticles), alignof(VfParticles), 0, particles,
                 "Particles that come out of the entity: smoke, sparks."),
        &r.particles);
    const std::vector<VfFieldDesc> tint = {field("rgb", VF_FIELD_U32, offsetof(VfTint, rgb), "0xRRGGBB"),
                                           field("amount", VF_FIELD_F32, offsetof(VfTint, amount),
                                                 "0: none, 1: nothing of its own colours is left")};
    add(describe(VF_COMPONENT_TINT, sizeof(VfTint), alignof(VfTint), 0, tint,
                 "A colour over the whole entity: the flash of a blow, frost. For the picture only."),
        &r.tint);
    const std::vector<VfFieldDesc> shake = {
        field("amount", VF_FIELD_F32, offsetof(VfShake, amount), "0: none, 1: as much as one can stand")};
    add(describe(VF_COMPONENT_SHAKE, sizeof(VfShake), alignof(VfShake), 0, shake,
                 "The camera that follows the entity trembles. For the picture only: the aim stays."),
        &r.shake);
    const std::vector<VfFieldDesc> light = {
        field("color", VF_FIELD_VEC3, offsetof(VfPointLight, color), "0..1 each"),
        field("radius", VF_FIELD_F32, offsetof(VfPointLight, radius), "metres, up to 14; 0: off"),
        field("offset", VF_FIELD_VEC3, offsetof(VfPointLight, offset), "metres from the entity"),
        field("flicker", VF_FIELD_F32, offsetof(VfPointLight, flicker),
              "0: steady, 1: like a fire in the wind")};
    add(describe(VF_COMPONENT_LIGHT, sizeof(VfPointLight), alignof(VfPointLight), 0, light,
                 "Light that goes with the entity: a torch in a hand. For the picture only; walls stop it."),
        &r.light);

    const std::vector<VfFieldDesc> clip = {
        field("who", VF_FIELD_ENTITY, offsetof(VfClipEvent, who), ""),
        field("name", VF_FIELD_STRING_ID, offsetof(VfClipEvent, name), "of the event: step, hit"),
        field("clip", VF_FIELD_STRING_ID, offsetof(VfClipEvent, clip), "")};
    std::string error;
    VF_VERIFY(e.events.add(describe(VF_EVENT_CLIP, sizeof(VfClipEvent), alignof(VfClipEvent), 0, clip,
                                    "An animation reached an event of its clip."),
                           8192, &r.clip_event, &error) == VF_OK,
              "core:clip_event was rejected");
    const std::vector<VfFieldDesc> lightning = {
        field("pos", VF_FIELD_DVEC3, offsetof(VfLightning, pos), "on top of the highest block"),
        field("power", VF_FIELD_F32, offsetof(VfLightning, power), "0..1")};
    VF_VERIFY(e.events.add(describe(VF_EVENT_LIGHTNING, sizeof(VfLightning), alignof(VfLightning), 0,
                                    lightning, "Lightning has struck near somebody."),
                           64, &r.lightning, &error) == VF_OK,
              "core:lightning was rejected");
    const std::vector<VfFieldDesc> sound = {
        field("pos", VF_FIELD_DVEC3, offsetof(VfSound, pos), "metres; with 'at': from its origin"),
        field("at", VF_FIELD_ENTITY, offsetof(VfSound, at), "the entity the sound goes along with"),
        field("sound", VF_FIELD_STRING_ID, offsetof(VfSound, sound), "see audio.list"),
        field("volume", VF_FIELD_F32, offsetof(VfSound, volume), "", &kOne),
        field("pitch", VF_FIELD_F32, offsetof(VfSound, pitch), "", &kOne)};
    VF_VERIFY(e.events.add(describe(VF_EVENT_SOUND, sizeof(VfSound), alignof(VfSound), 0, sound,
                                    "Plays a sound of the content packs once."),
                           1024, &r.sound, &error) == VF_OK,
              "core:sound was rejected");
    const std::vector<VfFieldDesc> burst = {
        field("pos", VF_FIELD_DVEC3, offsetof(VfBurst, pos), "metres; with 'at': from its origin"),
        field("at", VF_FIELD_ENTITY, offsetof(VfBurst, at), "the entity it begins at"),
        field("dir", VF_FIELD_VEC3, offsetof(VfBurst, dir), "where to; 0: up"),
        field("particles", VF_FIELD_STRING_ID, offsetof(VfBurst, particles), "see particles.list"),
        field("state", VF_FIELD_U32, offsetof(VfBurst, state), "the block whose pieces fly"),
        field("amount", VF_FIELD_F32, offsetof(VfBurst, amount), "times the count of the pack", &kOne)};
    VF_VERIFY(e.events.add(describe(VF_EVENT_BURST, sizeof(VfBurst), alignof(VfBurst), 0, burst,
                                    "Throws particles of the content packs once."),
                           1024, &r.burst, &error) == VF_OK,
              "core:burst was rejected");
    const std::vector<VfFieldDesc> chunk = {
        field("chunk", VF_FIELD_IVEC3, offsetof(VfChunkEvent, chunk), "times 32: its first voxel"),
        field("fresh", VF_FIELD_U32, offsetof(VfChunkEvent, fresh), "1: just as the generator makes it"),
        field("slept", VF_FIELD_U64, offsetof(VfChunkEvent, slept),
              "ticks it was not loaded, to about a second; 0: unknown")};
    const std::vector<VfFieldDesc> woke = {
        field("who", VF_FIELD_ENTITY, offsetof(VfWoke, who), ""),
        field("slept", VF_FIELD_U64, offsetof(VfWoke, slept), "ticks; 0: unknown")};
    LifeRuntime& life = e.voxels.living;
    VF_VERIFY(
        e.events.add(describe(VF_EVENT_CHUNK_LOADED, sizeof(VfChunkEvent), alignof(VfChunkEvent), 0, chunk,
                              "A chunk is there from this tick on."),
                     16384, &life.loaded, &error) == VF_OK &&
            e.events.add(describe(VF_EVENT_CHUNK_UNLOADED, sizeof(VfChunkEvent), alignof(VfChunkEvent), 0,
                                  chunk, "A chunk is not loaded any more; its persistent entities sleep."),
                         16384, &life.unloaded, &error) == VF_OK &&
            e.events.add(describe(VF_EVENT_WOKE, sizeof(VfWoke), alignof(VfWoke), 0, woke,
                                  "An entity is back with its chunk: make up for what it slept through."),
                         16384, &life.woke, &error) == VF_OK,
        "an event of the chunks was rejected");

    const auto query = [&](std::initializer_list<ecs::QueryTerm> terms) {
        const u32 q = e.world.query_create(terms.begin(), static_cast<u32>(terms.size()), &error);
        VF_VERIFY(q != 0, "an engine query was rejected");
        return q;
    };
    r.q_transform = query({{r.transform, VF_ACCESS_READ}, {r.body, VF_ACCESS_OPTIONAL_READ}});
    r.q_moved = query({{r.transform, VF_ACCESS_READ}, {r.previous, VF_ACCESS_WRITE}});
    r.q_new = query({{r.transform, VF_ACCESS_READ}, {r.previous, VF_ACCESS_WITHOUT}});
    r.q_numbers = query({{r.persistent, VF_ACCESS_READ}});
    r.q_walkers = query({{r.walk, VF_ACCESS_WRITE},
                         {r.transform, VF_ACCESS_READ},
                         {r.velocity, VF_ACCESS_WRITE},
                         {r.body, VF_ACCESS_READ},
                         {r.attach, VF_ACCESS_WITHOUT}});
    r.q_lights = query(
        {{r.light, VF_ACCESS_READ}, {r.transform, VF_ACCESS_READ}, {r.previous, VF_ACCESS_OPTIONAL_READ}});
    r.q_emitters = query({{r.emitter, VF_ACCESS_READ}, {r.transform, VF_ACCESS_OPTIONAL_READ}});
    r.q_particles = query({{r.particles, VF_ACCESS_READ}, {r.transform, VF_ACCESS_READ}});
    r.q_attached = query({{r.transform, VF_ACCESS_WRITE}, {r.attach, VF_ACCESS_WITH}});
    r.q_drawn = query({{r.model, VF_ACCESS_READ},
                       {r.transform, VF_ACCESS_OPTIONAL_READ},
                       {r.previous, VF_ACCESS_OPTIONAL_READ},
                       {r.anim, VF_ACCESS_OPTIONAL_READ},
                       {r.attach, VF_ACCESS_OPTIONAL_READ},
                       {r.view_model, VF_ACCESS_OPTIONAL_READ}});
    register_creature_types(e);
    // First: they set the velocities of this tick.
    add_system(e, "core:mind", {}, mind_system, VF_SYSTEM_FLAG_EXCLUSIVE | VF_SYSTEM_FLAG_VOXEL_READ);
    add_system(e, "core:walk", {}, walk_system, VF_SYSTEM_FLAG_EXCLUSIVE | VF_SYSTEM_FLAG_VOXEL_READ);
    add_system(e, "core:move",
               {{r.transform, VF_ACCESS_WRITE},
                {r.velocity, VF_ACCESS_READ},
                {r.attach, VF_ACCESS_WITHOUT},
                {r.body, VF_ACCESS_WITHOUT}},
               move_system);
    add_system(e, "core:physics",
               {{r.transform, VF_ACCESS_WRITE},
                {r.velocity, VF_ACCESS_WRITE},
                {r.body, VF_ACCESS_WRITE},
                {r.attach, VF_ACCESS_WITHOUT}},
               body_system, VF_SYSTEM_FLAG_VOXEL_READ);
    add_system(e, "core:animate", {{r.model, VF_ACCESS_READ}, {r.anim, VF_ACCESS_WRITE}}, animate_system);
    add_system(e, "core:animate_over", {{r.model, VF_ACCESS_READ}, {r.anim_over, VF_ACCESS_WRITE}},
               animate_over_system);
}

void begin_entity_tick(VfEngine& e) {
    const bool all = chunks_changed(e);
    if (e.entities.transform == 0) {
        return; // tests without them
    }
    VF_PROFILE_SCOPE("entities");
    give_numbers(e);
    wake_arrived(e, all);
    follow_holders(e);
    viewport_follow_tick(e);
    keep_previous(e);
    build_index(e);
    leave_unloaded(e);
}

void index_entities(VfEngine& e) {
    if (e.entities.transform == 0) {
        return;
    }
    give_numbers(e, false);
    build_index(e);
}

entity::References entity_references(VfEngine& e) {
    entity::References refs;
    refs.user = &e;
    refs.number_of = [](void* user, VfEntity id) -> u64 {
        const VfEngine& engine = *static_cast<VfEngine*>(user);
        if (!engine.world.alive(id)) {
            return 0;
        }
        const auto* p = static_cast<const VfPersistent*>(
            engine.world.get(id, *engine.world.component(engine.entities.persistent)));
        return p ? p->number : 0;
    };
    refs.entity_of = [](void* user, u64 number) {
        return entity_by_number(*static_cast<VfEngine*>(user), number);
    };
    return refs;
}

void number_entities(VfEngine& e) {
    give_numbers(e);
}

VfEntity entity_by_number(const VfEngine& e, u64 number) {
    const auto& all = e.entities.numbers;
    const auto it =
        std::lower_bound(all.begin(), all.end(), number, [](const auto& a, u64 n) { return a.first < n; });
    return number != 0 && it != all.end() && it->first == number && e.world.alive(it->second) ? it->second
                                                                                              : 0;
}

} // namespace vf
