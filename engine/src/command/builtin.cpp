// Built-in engine commands and queries. Each one is documented here and listed by cmd.list;
// docs/generated/commands.md is produced from the same data (cmd.list / cmd.describe).
#include "api/engine_api.h"
#include "app/engine.h"
#include "command/commands.h"
#include "core/log.h"
#include "core/memory.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

// ---- params helpers: strict, with readable errors ----

bool check_keys(yyjson_val* params, std::initializer_list<std::string_view> allowed, std::string* error) {
    if (!params || !yyjson_is_obj(params)) {
        return true;
    }
    size_t idx, max;
    yyjson_val *k, *v;
    yyjson_obj_foreach(params, idx, max, k, v) {
        const std::string_view key(yyjson_get_str(k), yyjson_get_len(k));
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) {
            std::string list;
            for (std::string_view a : allowed) {
                list += list.empty() ? std::string(a) : ", " + std::string(a);
            }
            *error = std::format("unknown parameter '{}' (allowed: {})", key, list.empty() ? "none" : list);
            return false;
        }
    }
    return true;
}

yyjson_val* param(yyjson_val* params, const char* key) {
    return params && yyjson_is_obj(params) ? yyjson_obj_get(params, key) : nullptr;
}

bool param_u64(yyjson_val* params, const char* key, u64 def, u64 min, u64 max, u64* out, std::string* error) {
    yyjson_val* v = param(params, key);
    if (!v) {
        *out = def;
        return true;
    }
    if (!yyjson_is_uint(v) || yyjson_get_uint(v) < min || yyjson_get_uint(v) > max) {
        *error = std::format("'{}' must be an integer in {}..{}", key, min, max);
        return false;
    }
    *out = yyjson_get_uint(v);
    return true;
}

bool param_str(yyjson_val* params, const char* key, std::string_view* out, std::string* error,
               bool required) {
    yyjson_val* v = param(params, key);
    if (!v) {
        if (required) {
            *error = std::format("missing required parameter '{}'", key);
            return false;
        }
        return true;
    }
    if (!yyjson_is_str(v)) {
        *error = std::format("'{}' must be a string", key);
        return false;
    }
    *out = std::string_view(yyjson_get_str(v), yyjson_get_len(v));
    return true;
}

double uptime_s(const VfEngine& e) {
    return static_cast<double>(platform::now_ns() - e.start_ns) / 1e9;
}

void write_sim_status(const VfEngine& e, JsonWriter& out) {
    out.begin_object();
    out.key("tick");
    out.u64(e.tick);
    out.key("paused");
    out.boolean(e.paused);
    out.key("speed");
    out.f64(e.speed);
    out.key("tick_rate");
    out.u64(e.args.tick_rate);
    out.key("fast");
    out.boolean(e.args.fast);
    out.end_object();
}

// ---- engine.* ----

VfResult engine_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_object();
    out.key("engine");
    out.string("VoxForge");
    out.key("abi");
    out.string(std::format("{}.{}", VF_ABI_MAJOR, VF_ABI_MINOR));
#if defined(VF_DEV)
    out.key("build");
    out.string("dev");
#else
    out.key("build");
    out.string("release");
#endif
    out.key("pid");
    out.u64(platform::process_id());
    out.key("uptime_s");
    out.f64(uptime_s(e));
    out.key("headless");
    out.boolean(e.args.headless);
    out.key("world_seed");
    out.u64(e.world_seed);
    out.key("sim");
    write_sim_status(e, out);
    out.key("game");
    if (e.game.loaded()) {
        out.begin_object();
        out.key("name");
        out.string(e.game.name());
        out.key("version");
        out.string(e.game.version());
        out.key("reloads");
        out.u64(e.game.reload_count());
        out.end_object();
    } else {
        out.null();
    }
    out.key("commands");
    out.u64(e.commands.all().size());
    out.key("systems");
    out.u64(e.systems.all().size());
    out.key("resources");
    out.u64(e.resources.all().size());
    out.key("log_dir");
    out.string(e.args.log_dir);
    out.end_object();
    return VF_OK;
}

VfResult engine_shutdown(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    VF_INFO("engine", "shutdown requested by command");
    e.quit = true;
    out.begin_object();
    out.key("ok");
    out.boolean(true);
    out.key("tick");
    out.u64(e.tick);
    out.end_object();
    return VF_OK;
}

// ---- cmd.* ----

void write_flags(u32 flags, JsonWriter& out) {
    out.begin_array();
    const std::pair<u32, const char*> names[] = {
        {VF_CMD_FLAG_AI_EXPOSED, "ai_exposed"},
        {VF_CMD_FLAG_DEV_ONLY, "dev_only"},
        {VF_CMD_FLAG_CHEAT, "cheat"},
        {VF_CMD_FLAG_UNDOABLE, "undoable"},
        {VF_CMD_FLAG_REQUIRES_PAUSE, "requires_pause"},
        {VF_CMD_FLAG_LONG_RUNNING, "long_running"},
    };
    for (auto [bit, name] : names) {
        if (flags & bit) {
            out.string(name);
        }
    }
    out.end_array();
}

VfResult cmd_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"prefix", "full"}, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val* full_v = param(p, "full");
    const bool full = full_v && yyjson_is_true(full_v);
    std::string_view prefix;
    if (!param_str(p, "prefix", &prefix, error, false))
        return VF_ERR_INVALID_ARG;
    std::vector<const CommandEntry*> list;
    for (const CommandEntry& c : e.commands.all()) {
        if (c.name.starts_with(prefix)) {
            list.push_back(&c);
        }
    }
    std::sort(list.begin(), list.end(), [](auto* a, auto* b) { return a->name < b->name; });
    out.begin_array();
    for (const CommandEntry* c : list) {
        out.begin_object();
        out.key("name");
        out.string(c->name);
        out.key("kind");
        out.string(cmd_kind_name(c->kind));
        out.key("owner");
        out.string(c->owner == kOwnerEngine ? "engine" : "game");
        out.key("doc");
        out.string(c->doc);
        if (full) {
            out.key("flags");
            write_flags(c->flags, out);
            out.key("params");
            e.commands.write_schema(*c, out);
        }
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

VfResult cmd_describe(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view name;
    if (!param_str(p, "name", &name, error, true))
        return VF_ERR_INVALID_ARG;
    const CommandEntry* c = e.commands.find(name);
    if (!c) {
        *error = std::format("unknown command '{}'", name);
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    out.key("name");
    out.string(c->name);
    out.key("kind");
    out.string(cmd_kind_name(c->kind));
    out.key("owner");
    out.string(c->owner == kOwnerEngine ? "engine" : "game");
    out.key("doc");
    out.string(c->doc);
    out.key("flags");
    write_flags(c->flags, out);
    out.key("cost");
    out.string(c->cost == VF_COST_EXPENSIVE ? "expensive" : c->cost == VF_COST_MEDIUM ? "medium" : "cheap");
    out.key("params");
    e.commands.write_schema(*c, out);
    if (!c->example_json.empty()) {
        out.key("example");
        out.raw(c->example_json);
    }
    out.end_object();
    return VF_OK;
}

// ---- log.read ----

VfResult log_read(VfEngine&, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"since_seq", "level", "module", "contains", "limit"}, error))
        return VF_ERR_INVALID_ARG;
    log::Filter f;
    u64 limit = 0;
    std::string_view level;
    if (!param_u64(p, "since_seq", 0, 0, ~0ull, &f.since_seq, error) ||
        !param_u64(p, "limit", 100, 1, 4096, &limit, error) || !param_str(p, "level", &level, error, false) ||
        !param_str(p, "module", &f.module, error, false) ||
        !param_str(p, "contains", &f.contains, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    f.limit = static_cast<usize>(limit);
    if (!level.empty() && !log::parse_level(level, &f.min_level)) {
        *error = "'level' must be one of trace, debug, info, warn, error";
        return VF_ERR_INVALID_ARG;
    }
    std::vector<log::Record> records;
    const u64 next = log::read(f, &records);
    out.begin_object();
    out.key("next_seq");
    out.u64(next);
    out.key("records");
    out.begin_array();
    for (const log::Record& r : records) {
        out.raw(r.json);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// ---- sim.* ----

VfResult sim_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    write_sim_status(e, out);
    return VF_OK;
}

VfResult sim_pause(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    e.paused = true;
    write_sim_status(e, out);
    return VF_OK;
}

VfResult sim_resume(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    e.paused = false;
    write_sim_status(e, out);
    return VF_OK;
}

VfResult sim_step(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"ticks"}, error))
        return VF_ERR_INVALID_ARG;
    u64 ticks = 0;
    if (!param_u64(p, "ticks", 1, 1, 100'000, &ticks, error))
        return VF_ERR_INVALID_ARG;
    e.paused = true; // stepping implies manual control
    const u64 t0 = platform::now_ns();
    u64 ran = 0;
    for (; ran < ticks && !e.quit; ++ran) {
        run_tick(e);
    }
    out.begin_object();
    out.key("tick");
    out.u64(e.tick);
    out.key("ran");
    out.u64(ran);
    out.key("ms");
    out.f64(static_cast<double>(platform::now_ns() - t0) / 1e6);
    out.end_object();
    return VF_OK;
}

VfResult sim_set_speed(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"speed"}, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val* v = param(p, "speed");
    if (!v || !yyjson_is_num(v) || yyjson_get_num(v) < 0.1 || yyjson_get_num(v) > 64.0) {
        *error = "'speed' must be a number in 0.1..64";
        return VF_ERR_INVALID_ARG;
    }
    e.speed = static_cast<float>(yyjson_get_num(v));
    write_sim_status(e, out);
    return VF_OK;
}

// ---- game / systems / memory ----

VfResult game_reload(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!e.game.loaded()) {
        *error = "no game is loaded";
        return VF_ERR_NOT_LOADED;
    }
    if (!e.game.reload(e, error)) {
        return VF_ERR_UNKNOWN;
    }
    out.begin_object();
    out.key("reloads");
    out.u64(e.game.reload_count());
    out.key("tick");
    out.u64(e.tick);
    out.end_object();
    return VF_OK;
}

VfResult systems_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_array();
    for (const SystemEntry& s : e.systems.all()) {
        out.begin_object();
        out.key("name");
        out.string(s.name);
        out.key("phase");
        out.u64(s.phase);
        out.key("every_n_ticks");
        out.u64(s.every_n_ticks);
        out.key("owner");
        out.string(s.owner == kOwnerEngine ? "engine" : "game");
        out.key("enabled");
        out.boolean(s.enabled);
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

VfResult mem_stats(VfEngine&, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_object();
    for (u32 t = 0; t < static_cast<u32>(mem::Tag::Count); ++t) {
        const mem::TagStats s = mem::stats(static_cast<mem::Tag>(t));
        out.key(mem::tag_name(static_cast<mem::Tag>(t)));
        out.begin_object();
        out.key("bytes");
        out.u64(s.bytes);
        out.key("allocations");
        out.u64(s.allocations);
        out.end_object();
    }
    out.end_object();
    return VF_OK;
}

// ---- resource.* ----

VfResult resource_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_array();
    for (const ResourceEntry* r : e.resources.all()) {
        out.begin_object();
        out.key("name");
        out.string(r->type.name);
        out.key("doc");
        out.string(r->type.doc);
        out.key("size");
        out.u64(r->type.size);
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

ResourceEntry* find_resource(VfEngine& e, yyjson_val* p, std::string* error) {
    std::string_view name;
    if (!param_str(p, "name", &name, error, true))
        return nullptr;
    ResourceEntry* r = e.resources.find(name);
    if (!r) {
        *error = std::format("unknown resource '{}' (see resource.list)", name);
    }
    return r;
}

VfResult resource_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name", "schema"}, error))
        return VF_ERR_INVALID_ARG;
    ResourceEntry* r = find_resource(e, p, error);
    if (!r)
        return error->starts_with("missing") ? VF_ERR_INVALID_ARG : VF_ERR_NOT_FOUND;
    yyjson_val* schema = param(p, "schema");
    out.begin_object();
    out.key("name");
    out.string(r->type.name);
    out.key("value");
    reflect::encode_json(r->type, r->data, out);
    if (schema && yyjson_is_true(schema)) {
        out.key("schema");
        reflect::write_json_schema(r->type, out);
    }
    out.end_object();
    return VF_OK;
}

VfResult resource_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name", "value"}, error))
        return VF_ERR_INVALID_ARG;
    ResourceEntry* r = find_resource(e, p, error);
    if (!r)
        return error->starts_with("missing") ? VF_ERR_INVALID_ARG : VF_ERR_NOT_FOUND;
    if (r->type.name.starts_with("core:")) {
        *error = std::format("'{}' is owned by the engine and read-only", r->type.name);
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* value = param(p, "value");
    if (!value || !yyjson_is_obj(value)) {
        *error = "'value' must be an object with the fields to change";
        return VF_ERR_INVALID_ARG;
    }
    if (!reflect::decode_json_merge(r->type, value, r->data, error)) {
        return VF_ERR_VALIDATION;
    }
    out.begin_object();
    out.key("name");
    out.string(r->type.name);
    out.key("value");
    reflect::encode_json(r->type, r->data, out);
    out.end_object();
    return VF_OK;
}

constexpr const char* kNoParams = R"({"type":"object","properties":{},"additionalProperties":false})";

} // namespace

void register_builtin_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"engine.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Engine overview: ABI, build, uptime, simulation state, loaded game, registry sizes.", kNoParams,
         engine_status},
        {"engine.shutdown", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Stops the engine after the current request (clean shutdown, logs flushed).", kNoParams,
         engine_shutdown},
        {"cmd.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Lists all commands and queries (engine and game) with one-line docs, sorted by name.",
         R"({"type":"object","properties":{"prefix":{"type":"string","description":"only names starting with this, e.g. \"sim.\""},"full":{"type":"boolean","default":false,"description":"also return flags and the params JSON Schema of each command"}},"additionalProperties":false})",
         cmd_list},
        {"cmd.describe", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Full description of one command: doc, flags, cost and the JSON Schema of its params.",
         R"({"type":"object","properties":{"name":{"type":"string","description":"command name, e.g. \"sim.step\""}},"required":["name"],"additionalProperties":false})",
         cmd_describe},
        {"log.read", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Reads recent log records (newest `limit` matching, oldest first). Poll with since_seq = previous "
         "next_seq.",
         R"({"type":"object","properties":{"since_seq":{"type":"integer","minimum":0,"description":"only records with seq >= this"},"level":{"type":"string","enum":["trace","debug","info","warn","error"],"description":"minimum level"},"module":{"type":"string","description":"exact module name, e.g. \"game\""},"contains":{"type":"string","description":"substring of the record"},"limit":{"type":"integer","minimum":1,"maximum":4096,"default":100}},"additionalProperties":false})",
         log_read},
        {"sim.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Simulation state: tick, paused, speed, tick rate.", kNoParams, sim_status},
        {"sim.pause", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Pauses the simulation (ticks stop; RPC keeps working).", kNoParams, sim_pause},
        {"sim.resume", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED, "Resumes real-time simulation.", kNoParams,
         sim_resume},
        {"sim.step", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Pauses the simulation and runs exactly `ticks` ticks now; returns when they are done.",
         R"({"type":"object","properties":{"ticks":{"type":"integer","minimum":1,"maximum":100000,"default":1}},"additionalProperties":false})",
         sim_step},
        {"sim.set_speed", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Sets the real-time speed multiplier (1 = tick_rate ticks per second). Ignored with --fast.",
         R"({"type":"object","properties":{"speed":{"type":"number","minimum":0.1,"maximum":64}},"required":["speed"],"additionalProperties":false})",
         sim_set_speed},
        {"game.reload", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Reloads the game module from disk now (state in engine resources survives).", kNoParams,
         game_reload},
        {"systems.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Registered systems with phase, period and owner.", kNoParams, systems_list},
        {"mem.stats", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED, "Live bytes and allocations per memory tag.",
         kNoParams, mem_stats},
        {"resource.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Lists world resources (engine and game singletons).", kNoParams, resource_list},
        {"resource.get", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Reads a resource as JSON; with schema=true also returns its JSON Schema.",
         R"({"type":"object","properties":{"name":{"type":"string","description":"e.g. \"core:time\""},"schema":{"type":"boolean","default":false}},"required":["name"],"additionalProperties":false})",
         resource_get},
        {"resource.set", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED | VF_CMD_FLAG_DEV_ONLY | VF_CMD_FLAG_CHEAT,
         "Changes fields of a game resource (partial update, validated against its schema). Journaled.",
         R"({"type":"object","properties":{"name":{"type":"string"},"value":{"type":"object","description":"fields to change"}},"required":["name","value"],"additionalProperties":false})",
         resource_set},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
