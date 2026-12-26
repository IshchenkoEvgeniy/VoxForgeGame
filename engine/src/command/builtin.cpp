// Built-in engine commands and queries. Each one is documented here and listed by cmd.list;
// docs/generated/commands.md is produced from the same data (cmd.list / cmd.describe).
#include "api/engine_api.h"
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/log.h"
#include "core/memory.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

// ---- params helpers: strict, with readable errors (command/params.h) ----

using params::check_keys;
yyjson_val* param(yyjson_val* p, const char* key) {
    return params::get(p, key);
}
bool param_u64(yyjson_val* p, const char* key, u64 def, u64 min, u64 max, u64* out, std::string* error) {
    return params::get_u64(p, key, def, min, max, out, error);
}
bool param_str(yyjson_val* p, const char* key, std::string_view* out, std::string* error, bool required) {
    return params::get_str(p, key, out, error, required);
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
    out.key("components");
    out.u64(e.world.components().size());
    out.key("entities");
    out.u64(e.world.entity_count());
    out.key("threads");
    out.u64(e.jobs.thread_count());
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

// ---- engine.crashes ----

VfResult engine_crashes(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    const std::string dir = platform::path_absolute(e.args.log_dir) + "/crashes";
    std::vector<std::string> names = platform::dir_list(dir);
    std::sort(names.rbegin(), names.rend()); // they begin with the time
    out.begin_object();
    out.key("reports");
    out.begin_array();
    for (const std::string& name : names) {
        if (!name.ends_with(".txt")) {
            continue;
        }
        const std::string stem = dir + "/" + name.substr(0, name.size() - 4);
        std::string text, ignored;
        (void)platform::file_read_all(stem + ".txt", &text, usize{1} << 20, &ignored);
        out.begin_object();
        out.key("path");
        out.string(stem + ".txt");
        out.key("what");
        out.string(std::string_view(text).substr(0, text.find('\n')));
        for (const auto& [key, suffix] : {std::pair{"journal", ".commands.jsonl"}, {"dump", ".dmp"}}) {
            out.key(key);
            const std::string file = stem + suffix;
            platform::file_exists(file) ? out.string(file) : out.null();
        }
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// ---- replay.status ----

VfResult replay_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    const ReplayRuntime& r = e.replay;
    out.begin_object();
    out.key("path");
    r.on() ? out.string(r.path) : out.null();
    out.key("playing");
    out.boolean(r.playing);
    out.key("ticks"); // run so far, and of the journal
    out.u64(e.ticks_run);
    out.key("end");
    out.u64(r.end_run);
    out.key("complete");
    out.boolean(r.complete);
    out.key("played");
    out.u64(r.played);
    out.key("skipped");
    out.u64(r.skipped);
    out.key("failed");
    out.u64(r.failed);
    out.key("first_failure");
    r.failed ? out.string(r.first_failure) : out.null();
    out.key("notes");
    out.begin_array();
    for (const std::string& n : r.notes) {
        out.string(n);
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

// Wall-clock tick durations since the last reset (at most the last TickTimes::kCapacity ticks).
VfResult profiler_tick_stats(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"reset"}, error))
        return VF_ERR_INVALID_ARG;
    bool reset = false;
    if (!params::get_bool(p, "reset", false, &reset, error))
        return VF_ERR_INVALID_ARG;
    const TickTimes& t = e.tick_times;
    const usize n = static_cast<usize>(std::min<u64>(t.count, TickTimes::kCapacity));
    std::vector<float> v(t.ms, t.ms + n);
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (float x : v) {
        sum += x;
    }
    auto pct = [&](double q) {
        return n == 0 ? 0.0 : static_cast<double>(v[static_cast<usize>(q * (n - 1) + 0.5)]);
    };
    out.begin_object();
    out.key("ticks");
    out.u64(t.count);
    out.key("sampled");
    out.u64(n);
    out.key("mean_ms");
    out.f64(n == 0 ? 0.0 : sum / static_cast<double>(n));
    out.key("p50_ms");
    out.f64(pct(0.50));
    out.key("p99_ms");
    out.f64(pct(0.99));
    out.key("max_ms");
    out.f64(n == 0 ? 0.0 : static_cast<double>(v.back()));
    out.key("threads");
    out.u64(e.jobs.thread_count());
    out.end_object();
    if (reset) {
        e.tick_times.count = 0;
    }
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

const char* phase_name(VfPhaseId phase) {
    switch (phase) {
    case VF_PHASE_BEGIN_TICK:
        return "begin_tick";
    case VF_PHASE_PRE_TICK:
        return "pre_tick";
    case VF_PHASE_TICK:
        return "tick";
    case VF_PHASE_POST_TICK:
        return "post_tick";
    case VF_PHASE_WORLD_UPDATE:
        return "world_update";
    case VF_PHASE_END_TICK:
        return "end_tick";
    default:
        return "unknown";
    }
}

const char* access_name(u32 access) {
    switch (access) {
    case VF_ACCESS_READ:
        return "read";
    case VF_ACCESS_WRITE:
        return "write";
    case VF_ACCESS_OPTIONAL_READ:
        return "optional_read";
    case VF_ACCESS_OPTIONAL_WRITE:
        return "optional_write";
    case VF_ACCESS_WITH:
        return "with";
    case VF_ACCESS_WITHOUT:
        return "without";
    case VF_ACCESS_LOOKUP:
        return "lookup";
    default:
        return "unknown";
    }
}

VfResult systems_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    // Execution order: phase by phase, as the scheduler runs them.
    out.begin_array();
    for (VfPhaseId phase = VF_PHASE_BEGIN_TICK; phase <= VF_PHASE_END_TICK; ++phase) {
        u32 order = 0;
        for (u32 index : e.systems.schedule(phase)) {
            const SystemEntry& s = e.systems.all()[index];
            out.begin_object();
            out.key("name");
            out.string(s.name);
            out.key("phase");
            out.string(phase_name(s.phase));
            out.key("order");
            out.u64(order++);
            out.key("wave");
            out.u64(s.wave);
            out.key("every_n_ticks");
            out.u64(s.every_n_ticks);
            out.key("owner");
            out.string(s.owner == kOwnerEngine ? "engine" : "game");
            out.key("enabled");
            out.boolean(s.enabled);
            if (!s.mode.empty()) {
                out.key("mode");
                out.string(s.mode);
            }
            out.key("exclusive");
            out.boolean((s.flags & VF_SYSTEM_FLAG_EXCLUSIVE) != 0);
            out.key("voxels");
            out.string(s.voxel_fn                              ? "changes"
                       : (s.flags & VF_SYSTEM_FLAG_VOXEL_EDIT) ? "edit"
                       : (s.flags & VF_SYSTEM_FLAG_VOXEL_READ) ? "read"
                                                               : "none");
            out.key("terms");
            out.begin_array();
            for (const ecs::QueryTerm& t : s.terms) {
                const ecs::ComponentEntry* c = e.world.component(t.component);
                out.begin_object();
                out.key("component");
                out.string(c ? c->type.name : std::string("?"));
                out.key("access");
                out.string(access_name(t.access));
                out.end_object();
            }
            out.end_array();
            out.key("resources");
            out.begin_array();
            for (const VfResourceAccess& ra : s.resources) {
                const ResourceEntry* r = e.resources.get(ra.resource);
                out.begin_object();
                out.key("resource");
                out.string(r ? r->type.name : std::string("?"));
                out.key("access");
                out.string(access_name(ra.access));
                out.end_object();
            }
            out.end_array();
            out.end_object();
        }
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
        *error = std::format("'{}' is owned by the engine and read-only{}", r->type.name,
                             r->type.name == VF_RESOURCE_DAY ? " (see world.time.set)" : "");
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
        {"engine.crashes", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Reports about crashes and lost graphics cards of engines with this log folder, newest first (10 "
         "are "
         "kept): the text (what, tick, stack), the command journal for `vfctl replay`, a minidump.",
         kNoParams, engine_crashes},
        {"replay.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "How far --replay is: ticks run and the end of the journal, commands played, skipped (editors, "
         "files) "
         "and failed; a failure means that the replay went another way than the run. sim.step moves it on; "
         "at "
         "the end the simulation pauses.",
         kNoParams, replay_status},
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
        {"profiler.tick_stats", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Wall-clock tick durations since the last reset (the last 4096 ticks at most): mean, p50, p99 "
         "and max in ms. reset=true starts a new window after reading. Profiling only: logic never "
         "sees wall time.",
         R"({"type":"object","properties":{"reset":{"type":"boolean","default":false}},"additionalProperties":false})",
         profiler_tick_stats},
        {"sim.set_speed", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Sets the real-time speed multiplier (1 = tick_rate ticks per second). Ignored with --fast.",
         R"({"type":"object","properties":{"speed":{"type":"number","minimum":0.1,"maximum":64}},"required":["speed"],"additionalProperties":false})",
         sim_set_speed},
        {"game.reload", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Reloads the game module from disk now (state in engine resources survives).", kNoParams,
         game_reload},
        {"systems.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Registered systems in execution order: phase, order, period, owner, component terms and declared "
         "resources.",
         kNoParams, systems_list},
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
    register_ecs_commands(e);
    register_entity_commands(e);
    register_physics_commands(e);
    register_audio_commands(e);
    register_nav_commands(e);
    register_day_commands(e);
    register_weather_commands(e);
    register_saves_commands(e);
    register_fluid_commands(e);
    register_particle_commands(e);
    register_content_commands(e);
    register_creature_commands(e);
    register_input_commands(e);
    register_ui_commands(e);
    register_model_commands(e);
    register_modifier_commands(e);
    register_generate_commands(e);
    register_rig_commands(e);
    register_view_commands(e);
    register_render_commands(e);
    register_blocks_commands(e);
    register_box_commands(e);
    register_plan_commands(e);
    register_wiki_commands(e);
    register_board_commands(e);
    register_stages_commands(e);
    register_launcher_commands(e);
    register_world_commands(e);
    register_blueprint_commands(e);
}

} // namespace vf
