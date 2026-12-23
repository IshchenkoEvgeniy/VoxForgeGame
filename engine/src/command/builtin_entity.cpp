// Entities in the world: entity.near, entity.find, entity.models, entity.stats (ADR-056).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/strings.h"
#include "voxel/volume.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

constexpr u64 kMaxHits = 1000;

VfResult entity_near(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 limit = 0;
    if (!check_keys(p, {"pos", "radius", "with", "limit"}, error) ||
        !params::get_u64(p, "limit", 20, 1, kMaxHits, &limit, error)) {
        return VF_ERR_INVALID_ARG;
    }
    VfNearQuery q{{}, 16, static_cast<u32>(limit)};
    yyjson_val* pos = params::get(p, "pos");
    if (!pos || !yyjson_is_arr(pos) || yyjson_arr_size(pos) != 3 || !yyjson_is_num(yyjson_arr_get(pos, 0)) ||
        !yyjson_is_num(yyjson_arr_get(pos, 1)) || !yyjson_is_num(yyjson_arr_get(pos, 2))) {
        *error = "'pos' must be [x, y, z] in metres";
        return VF_ERR_INVALID_ARG;
    }
    q.center = {yyjson_get_num(yyjson_arr_get(pos, 0)), yyjson_get_num(yyjson_arr_get(pos, 1)),
                yyjson_get_num(yyjson_arr_get(pos, 2))};
    if (yyjson_val* r = params::get(p, "radius")) {
        q.radius = yyjson_is_num(r) ? static_cast<f32>(yyjson_get_num(r)) : -1.0f;
        if (!(q.radius >= 0 && q.radius <= VF_NEAR_MAX_RADIUS)) {
            *error = "'radius' must be 0..256";
            return VF_ERR_INVALID_ARG;
        }
    }
    std::vector<const ecs::ComponentEntry*> with;
    if (yyjson_val* names = params::get(p, "with")) {
        if (!yyjson_is_arr(names)) {
            *error = "'with' must be an array of component names";
            return VF_ERR_INVALID_ARG;
        }
        size_t i, n;
        yyjson_val* v;
        yyjson_arr_foreach(names, i, n, v) {
            const std::string_view name = yyjson_is_str(v) ? yyjson_get_str(v) : "";
            const ecs::ComponentEntry* c = e.world.find_component(name);
            if (!c) {
                *error = std::format("unknown component '{}' (see ecs.components)", name);
                return VF_ERR_NOT_FOUND;
            }
            with.push_back(c);
        }
    }
    index_entities(e);
    std::vector<VfNearHit> hits(limit);
    const u32 n = e.entities.index.near(q, hits.data(), [&](VfEntity id) {
        for (const ecs::ComponentEntry* c : with) {
            if (!e.world.has(id, *c)) {
                return false;
            }
        }
        return e.world.alive(id);
    });
    const ecs::ComponentEntry& transform = *e.world.component(e.entities.transform);
    const ecs::ComponentEntry& model = *e.world.component(e.entities.model);
    out.begin_object();
    out.key("count");
    out.u64(n);
    out.key("entities");
    out.begin_array();
    for (u32 i = 0; i < n; ++i) {
        const auto& t = *static_cast<const VfTransform*>(e.world.get(hits[i].entity, transform));
        const auto* m = static_cast<const VfModelRef*>(e.world.get(hits[i].entity, model));
        out.begin_object();
        out.key("id");
        out.u64(hits[i].entity);
        out.key("distance");
        out.f64(static_cast<f64>(hits[i].distance));
        out.key("pos");
        out.begin_array();
        out.f64(t.pos.x);
        out.f64(t.pos.y);
        out.f64(t.pos.z);
        out.end_array();
        if (m) {
            out.key("model");
            out.string(strings::get(m->model));
        }
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult entity_find(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 number = 0;
    if (!check_keys(p, {"number"}, error) || !params::get_u64(p, "number", 0, 0, ~u64{0}, &number, error)) {
        return VF_ERR_INVALID_ARG;
    }
    index_entities(e);
    const VfEntity id = entity_by_number(e, number);
    IVec3 chunk;
    const bool asleep = e.entities.sleep.chunk_of(number, &chunk);
    if (number == 0 || (id == 0 && !asleep)) {
        *error = std::format("no entity has the number {}", number);
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    out.key("asleep");
    out.boolean(asleep);
    if (asleep) {
        out.key("chunk");
        out.begin_array();
        out.i64(chunk.x);
        out.i64(chunk.y);
        out.i64(chunk.z);
        out.end_array();
    } else {
        out.key("id");
        out.u64(id);
    }
    out.end_object();
    return VF_OK;
}

VfResult entity_models(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    out.key("models");
    out.begin_array();
    for (const entity::EntityModel& m : e.entities.models.all()) {
        out.begin_object();
        out.key("name");
        out.string(m.name);
        out.key("path");
        out.string(m.path);
        const IVec3 size = m.model.bounds().size();
        out.key("size"); // metres
        out.begin_array();
        for (const i32 v : {size.x, size.y, size.z}) {
            out.f64(static_cast<f64>(v) * static_cast<f64>(m.metres));
        }
        out.end_array();
        out.key("bones");
        out.begin_array();
        for (const model::Bone& b : m.model.rig.bones) {
            out.string(b.name);
        }
        out.end_array();
        out.key("options"); // for core:variant
        out.begin_array();
        std::vector<VfStringId> seen;
        for (const VfStringId o : m.options) {
            if (o != 0 && std::find(seen.begin(), seen.end(), o) == seen.end()) {
                seen.push_back(o);
                out.string(strings::get(o));
            }
        }
        out.end_array();
        out.key("colors");
        out.begin_array();
        for (const entity::ColorSlot& s : m.slots) {
            out.string(strings::get(s.name));
        }
        out.end_array();
        out.key("clips");
        out.begin_array();
        for (const entity::ClipInfo& c : m.clips) {
            out.begin_object();
            out.key("name");
            out.string(c.clip->name);
            out.key("seconds");
            out.f64(static_cast<f64>(c.period));
            out.key("loop");
            out.string(model::loop_name(c.clip->loop));
            out.key("events");
            out.begin_array();
            for (const model::ClipEvent& ev : c.clip->events) {
                out.string(ev.name);
            }
            out.end_array();
            out.end_object();
        }
        out.end_array();
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult entity_stats(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const EntityRuntime& r = e.entities;
    out.begin_object();
    out.key("entities");
    out.u64(e.world.entity_count());
    out.key("asleep");
    out.u64(r.sleep.count());
    out.key("next_number");
    out.u64(r.next_number);
    out.key("fell_asleep"); // since the start, as the rest
    out.u64(r.slept_total);
    out.key("woke");
    out.u64(r.woken_total);
    out.key("gone_with_chunk");
    out.u64(r.gone_total);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_entity_commands(VfEngine& e) {
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"entity.near", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Entities with core:transform around a point, nearest first, with their distance, position and "
         "model.",
         R"({"type":"object","properties":{"pos":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"metres"},"radius":{"type":"number","minimum":0,"maximum":256,"default":16},"with":{"type":"array","items":{"type":"string"},"description":"only entities with these components"},"limit":{"type":"integer","minimum":1,"maximum":1000,"default":20}},"required":["pos"],"additionalProperties":false})",
         entity_near},
        {"entity.find", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The entity with a number (core:persistent): its id, or the chunk it sleeps in while that is not "
         "loaded.",
         R"({"type":"object","properties":{"number":{"type":"integer","minimum":1}},"required":["number"],"additionalProperties":false})",
         entity_find},
        {"entity.models", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Models for core:model (<pack>/entities/*.vfmodel.toml) with size, bones for core:attach, clips "
         "for core:anim, options and colours for core:variant.",
         kNone, entity_models},
        {"entity.stats", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "How many entities live and sleep; how many fell asleep, woke or went with their chunk so far.",
         kNone, entity_stats},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
