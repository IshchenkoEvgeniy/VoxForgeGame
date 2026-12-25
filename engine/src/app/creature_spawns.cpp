// Creatures come and go: the kinds with `spawn`, `despawn` (app/creatures.h).
#include "app/creature_tools.h"
#include "app/creatures.h"
#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"
#include "core/strings.h"
#include "world/cells.h"
#include "world/light_probe.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

constexpr f32 kPi = 3.14159265f;
constexpr int kTries = 12;  // places looked at for one appearance
constexpr i32 kHeight = 12; // metres up and down from the one it appears around

struct Awake {
    VfEntity id;
    VfDVec3 pos;
};

bool ground_fits(const VfEngine& e, const VfDVec3& at, const std::vector<std::string>& names) {
    if (names.empty()) {
        return true;
    }
    const f64 below = std::ceil(at.y) - 1; // the block it stands on, a slab in its own cell, too
    u32 state = 0;
    if (!e.voxels.world.get(
            {static_cast<i32>(std::floor(at.x)), static_cast<i32>(below), static_cast<i32>(std::floor(at.z))},
            world::kBlocks, &state)) {
        return false;
    }
    const world::VoxelType& t = e.voxels.registry.type_of(static_cast<world::VoxelState>(state));
    return std::ranges::any_of(names, [&](const std::string& n) {
        return n == t.name || std::ranges::find(t.behavior.tags, n) != t.behavior.tags.end();
    });
}

i32 name_number(std::string_view s) { // the same in every run, unlike std::hash
    u32 h = 2166136261u;
    for (const char c : s) {
        h = (h ^ static_cast<u8>(c)) * 16777619u;
    }
    return static_cast<i32>(h);
}

bool alone(const VfDVec3& p, const std::vector<Awake>& all, f32 metres) {
    return std::ranges::none_of(all, [&](const Awake& a) {
        return std::hypot(p.x - a.pos.x, p.y - a.pos.y, p.z - a.pos.z) < static_cast<f64>(metres);
    });
}

void appear(VfEngine& e, const CreatureKind& k, const std::vector<Awake>& awake, u32 room, u64 dice) {
    const CreatureSpawn& s = k.spawn;
    const Awake& around = awake[noise::mix(dice) % awake.size()];
    world::Cells cells(e.voxels.world, e.voxels.registry, e.voxels.blocks.collision());
    world::LightProbe probe(e.voxels.world, e.voxels.light);
    const nav::Walker w{k.body.width, k.body.height, k.body.step, k.jump, k.drop, k.body.climb > 0};
    const auto fits = [&](VfDVec3* p) {
        return creature::floor_at(cells, w, p, kHeight) && ground_fits(e, *p, s.ground) &&
               creature::light_fits(creature::brightness(e, probe, {p->x, p->y + 0.5, p->z}), s.light,
                                    s.dark) &&
               alone(*p, awake, s.near);
    };
    VfDVec3 first{};
    bool found = false;
    for (int i = 0; i < kTries && !found; ++i) {
        const f64 a = static_cast<f64>(creature::roll(&dice, -kPi, kPi)),
                  d = static_cast<f64>(creature::roll(&dice, s.near, s.far));
        first = {around.pos.x + std::sin(a) * d, around.pos.y, around.pos.z + std::cos(a) * d};
        found = fits(&first);
    }
    if (!found) {
        return;
    }
    const u32 span = s.group_hi - s.group_lo + 1;
    const u32 n = std::min(room, s.group_lo + std::min(span - 1, static_cast<u32>(creature::roll(&dice) *
                                                                                  static_cast<f32>(span))));
    for (u32 i = 0, tries = 0; i < n && tries < n * 4; ++tries) {
        VfDVec3 p = first;
        if (i > 0) {
            p.x += static_cast<f64>(creature::roll(&dice, -4, 4));
            p.z += static_cast<f64>(creature::roll(&dice, -4, 4));
            if (!fits(&p)) {
                continue;
            }
        }
        std::string error;
        if (spawn_creature(e, k, p, creature::roll(&dice, 0, 360), &error, true) == 0) {
            VF_ERROR("content", "creature '{}': {}", k.name, error);
            return;
        }
        ++i;
    }
}

} // namespace

namespace creature {

bool components(const VfEngine& e, const CreatureKind& k, Components* out, std::string* why) {
    yyjson_doc* doc = yyjson_read(k.with.data(), k.with.size(), 0);
    size_t idx, max;
    yyjson_val *key, *v;
    yyjson_obj_foreach(yyjson_doc_get_root(doc), idx, max, key, v) {
        const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
        const ecs::ComponentEntry* c = e.world.find_component(name);
        if (!c || (!c->tag && !yyjson_is_obj(v))) {
            *why = c ? std::format("'with': '{}' must be a table with fields", name)
                     : std::format("'with': '{}' is no component of the engine or the game", name);
            break;
        }
        std::vector<u8> value(c->type.size);
        std::string error;
        if (!c->tag && !reflect::decode_json(c->type, v, value.data(), &error)) {
            *why = std::format("'with': '{}': {}", name, error);
            break;
        }
        out->emplace_back(c, std::move(value));
    }
    yyjson_doc_free(doc);
    return why->empty();
}

} // namespace creature

VfEntity spawn_creature(VfEngine& e, const CreatureKind& k, const VfDVec3& at, f32 yaw, std::string* error,
                        bool natural) {
    creature::Components more;
    error->clear();
    if (!k.with.empty() && !creature::components(e, k, &more, error)) {
        return 0;
    }
    const EntityRuntime& r = e.entities;
    VfEntity id = 0;
    e.world.create(1, &id);
    const auto set = [&](VfComponentId c, const void* value) {
        e.world.set(id, *e.world.component(c), value);
    };
    const VfTransform place{at, {0, yaw, 0}, 1};
    const VfVelocity velocity{};
    const VfWalk walk{at, 3, 0.5f, k.jump, k.drop, k.turn, 0, 0, 0};
    VfMind mind{};
    mind.kind = k.id;
    mind.since = -1;
    set(r.transform, &place);
    set(r.velocity, &velocity);
    set(r.body, &k.body);
    set(r.walk, &walk);
    set(e.creatures.mind, &mind);
    if (k.side != 0) {
        const VfSide side{k.side, 1, 1};
        set(e.creatures.side, &side);
    }
    if (k.model != 0) {
        const VfModelRef model{k.model};
        set(r.model, &model);
        VfAnim anim{};
        anim.clip = k.idle;
        anim.speed = anim.blend = 1;
        anim.fade = 0.2f;
        set(r.anim, &anim);
    }
    if (k.persistent) {
        const VfPersistent number{};
        set(r.persistent, &number);
    }
    for (const auto& [c, value] : more) {
        e.world.set(id, *c, value.data());
    }
    ++e.creatures.spawned_total;
    e.events.begin_merge(e.tick);
    const VfSpawned ev{id, k.id, natural ? 1u : 0u};
    (void)e.events.append(*e.events.get(e.creatures.spawned), &ev, 1);
    e.events.end_merge();
    return id;
}

void run_spawns(VfEngine& e) {
    CreatureRuntime& c = e.creatures;
    if (c.kinds.empty()) {
        return;
    }
    VF_PROFILE_SCOPE("spawns");
    const u64 second = std::max<u64>(1, e.args.tick_rate);
    std::vector<const CreatureKind*> due;
    u64 i = 0;
    for (const auto& [name, k] : c.kinds) {
        const u64 period = std::max<u64>(1, static_cast<u64>(k.spawn.every * static_cast<f32>(second)));
        if (k.spawn.on && (e.tick + 7 * i) % period == 0 &&
            creature::hour_fits(e, k.spawn.hour_from, k.spawn.hour_to)) {
            due.push_back(&k);
        }
        ++i;
    }
    const bool leave = e.tick % second == 0;
    if (due.empty() && !leave) {
        return;
    }
    std::vector<Awake> awake;
    e.world.query_each(c.q_awake, [&](const VfEntity* ids, u32 count, void* const* columns) {
        for (u32 j = 0; j < count; ++j) {
            awake.push_back({ids[j], static_cast<const VfTransform*>(columns[0])[j].pos});
        }
    });
    if (awake.empty()) {
        return;
    }
    std::sort(awake.begin(), awake.end(), [](const Awake& a, const Awake& b) { return a.id < b.id; });
    std::map<VfStringId, u32> living;
    std::vector<VfEntity> gone;
    e.world.query_each(c.q_minds, [&](const VfEntity* ids, u32 count, void* const* columns) {
        for (u32 j = 0; j < count; ++j) {
            const VfMind& m = static_cast<const VfMind*>(columns[0])[j];
            const auto kind = c.by_id.find(m.kind);
            if (leave && kind != c.by_id.end() && kind->second->despawn > 0 && !kind->second->persistent &&
                alone(static_cast<const VfTransform*>(columns[2])[j].pos, awake, kind->second->despawn)) {
                gone.push_back(ids[j]);
            } else {
                ++living[m.kind];
            }
        }
    });
    std::sort(gone.begin(), gone.end());
    for (const VfEntity id : gone) {
        e.world.destroy(id);
    }
    c.gone_total += gone.size();
    for (const CreatureKind* k : due) {
        const u32 now = living[k->id];
        if (now < k->spawn.most) {
            const u64 dice = noise::hash3(e.world_seed ^ e.tick, name_number(k->name), 0, 0);
            appear(e, *k, awake, k->spawn.most - now, dice);
        }
    }
}

} // namespace vf
