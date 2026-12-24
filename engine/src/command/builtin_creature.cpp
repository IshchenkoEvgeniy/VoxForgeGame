// creature.*: kinds of creatures of the content packs and what each one has in mind (app/creatures.h).
#include "app/creatures.h"
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/strings.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

VfResult creature_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::map<VfStringId, u64> living;
    e.world.query_each(e.creatures.q_minds, [&](const VfEntity*, u32 count, void* const* columns) {
        for (u32 i = 0; i < count; ++i) {
            ++living[static_cast<const VfMind*>(columns[0])[i].kind];
        }
    });
    out.begin_array();
    for (const auto& [name, k] : e.creatures.kinds) {
        out.begin_object();
        out.key("name");
        out.string(name);
        out.key("side");
        out.string(strings::get(k.side));
        out.key("model");
        out.string(strings::get(k.model));
        out.key("living");
        out.u64(living[k.id]);
        out.key("behaviour");
        out.begin_array();
        for (const CreatureRule& r : k.rules) {
            out.string(strings::get(r.name));
        }
        out.end_array();
        out.key("appears");
        out.boolean(k.spawn.on);
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

VfResult creature_spawn(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view kind;
    f64 yaw = 0;
    if (!params::check_keys(p, {"kind", "pos", "yaw"}, error) ||
        !params::get_str(p, "kind", &kind, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* pos = params::get(p, "pos");
    VfDVec3 at{NAN, NAN, NAN};
    if (pos && yyjson_is_arr(pos) && yyjson_arr_size(pos) == 3) {
        const auto n = [&](size_t i) {
            yyjson_val* v = yyjson_arr_get(pos, i);
            return yyjson_is_num(v) ? yyjson_get_num(v) : f64{NAN};
        };
        at = {n(0), n(1), n(2)};
    }
    if (yyjson_val* v = params::get(p, "yaw")) {
        yaw = yyjson_is_num(v) ? yyjson_get_num(v) : f64{NAN};
    }
    if (!(std::abs(at.x) < 1e7 && std::abs(at.y) < 1e7 && std::abs(at.z) < 1e7 && std::abs(yaw) <= 360)) {
        *error = "'pos' must be [x, y, z] in metres, 'yaw' degrees";
        return VF_ERR_INVALID_ARG;
    }
    const auto it = e.creatures.kinds.find(kind);
    if (it == e.creatures.kinds.end()) {
        *error = std::format("unknown creature '{}' (see creature.list)", kind);
        return VF_ERR_NOT_FOUND;
    }
    const VfEntity id = spawn_creature(e, it->second, at, static_cast<f32>(yaw), error);
    if (id == 0) {
        return VF_ERR_VALIDATION;
    }
    out.begin_object();
    out.key("id");
    out.u64(id);
    out.end_object();
    return VF_OK;
}

VfResult creature_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 id = 0;
    if (!params::check_keys(p, {"entity"}, error) ||
        !params::get_u64(p, "entity", 0, 0, ~u64{0}, &id, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const CreatureRuntime& c = e.creatures;
    if (id != 0) {
        const auto* m = e.world.alive(id)
                            ? static_cast<const VfMind*>(e.world.get(id, *e.world.component(c.mind)))
                            : nullptr;
        if (!m) {
            *error = std::format("entity {} is not there or has no core:mind", id);
            return VF_ERR_NOT_FOUND;
        }
        out.begin_object();
        out.key("kind");
        out.string(strings::get(m->kind));
        out.key("doing");
        out.string(strings::get(m->doing));
        out.key("target");
        out.u64(m->target);
        out.key("sees");
        out.boolean((m->flags & VF_MIND_SEES) != 0);
        out.key("hears");
        out.boolean((m->flags & VF_MIND_HEARS) != 0);
        out.key("close");
        out.boolean((m->flags & VF_MIND_CLOSE) != 0);
        out.key("noticed_before");
        m->since < 0 ? out.null() : out.f64(std::round(static_cast<f64>(m->since) * 100) / 100);
        out.key("scared");
        out.f64(std::round(static_cast<f64>(m->scared) * 100) / 100);
        out.key("known");
        out.begin_array();
        for (const f64 v : {m->known.x, m->known.y, m->known.z}) {
            out.f64(std::round(v * 100) / 100);
        }
        out.end_array();
        out.end_object();
        return VF_OK;
    }
    std::map<std::string, u64> doing;
    u64 living = 0;
    e.world.query_each(c.q_minds, [&](const VfEntity*, u32 count, void* const* columns) {
        for (u32 i = 0; i < count; ++i) {
            ++doing[std::string(strings::get(static_cast<const VfMind*>(columns[0])[i].doing))];
        }
        living += count;
    });
    out.begin_object();
    out.key("living");
    out.u64(living);
    out.key("doing");
    out.begin_object();
    for (const auto& [name, n] : doing) {
        out.key(name.empty() ? "nothing" : name);
        out.u64(n);
    }
    out.end_object();
    out.key("spawned");
    out.u64(c.spawned_total);
    out.key("gone");
    out.u64(c.gone_total);
    out.key("thoughts");
    out.u64(c.thoughts);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_creature_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"creature.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Kinds of creatures of the content packs (<pack>/creatures/*.toml), their behaviour in order and "
         "how "
         "many live.",
         R"({"type":"object","properties":{},"additionalProperties":false})", creature_list},
        {"creature.spawn", CmdKind::Command,
         VF_CMD_FLAG_AI_EXPOSED | VF_CMD_FLAG_DEV_ONLY | VF_CMD_FLAG_CHEAT,
         "A creature of this kind at pos (feet), with all components its file names.",
         R"({"type":"object","properties":{"kind":{"type":"string","description":"pack:name"},"pos":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"yaw":{"type":"number","minimum":-360,"maximum":360,"default":0}},"required":["kind","pos"],"additionalProperties":false})",
         creature_spawn},
        {"creature.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "What all creatures do, how many appeared and went. entity: what it does, whom it has in mind, "
         "whether it sees or hears them, seconds since it noticed them.",
         R"({"type":"object","properties":{"entity":{"type":"integer","minimum":1}},"additionalProperties":false})",
         creature_status},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
