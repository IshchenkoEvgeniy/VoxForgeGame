// Implementation of the VfEngineApi table (engine/include/vf/vf_api.h).
// Rules: docs/rules/ffi.md — validate everything, never throw, report details via last_error.
#include "api/engine_api.h"

#include "app/engine.h"
#include "command/commands.h"
#include "core/log.h"
#include "core/memory.h"
#include "core/strings.h"

#include <algorithm>
#include <string>

#if defined(TRACY_ENABLE)
#include <tracy/Tracy.hpp>
#include <tracy/TracyC.h>
#endif

namespace vf::api {
namespace {

thread_local std::string t_last_error;

std::string_view to_view(VfStr s) {
    return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view();
}
VfStr to_str(std::string_view s) {
    return VfStr{s.data(), s.size()};
}

VfResult fail(VfResult code, std::string message) {
    t_last_error = std::move(message);
    return code;
}

// ---- diagnostics ----

VfStr api_last_error(VfEngine*) {
    return to_str(t_last_error);
}

void api_log(VfEngine*, uint32_t level, VfStr module, VfStr file, uint32_t line, VfStr msg) {
    const auto lvl = static_cast<log::Level>(std::min<uint32_t>(level, VF_LOG_ERROR));
    log::write(lvl, to_view(module), to_view(file), line, to_view(msg));
}

uint64_t api_profile_begin(VfEngine*, VfStr zone_name, VfStr file, uint32_t line) {
#if defined(TRACY_ENABLE)
    const uint64_t srcloc = ___tracy_alloc_srcloc_name(line, file.ptr ? file.ptr : "", file.len, "", 0,
                                                       zone_name.ptr ? zone_name.ptr : "", zone_name.len, 0);
    const TracyCZoneCtx ctx = ___tracy_emit_zone_begin_alloc(srcloc, 1);
    return (static_cast<uint64_t>(ctx.id) << 32) | static_cast<uint32_t>(ctx.active);
#else
    (void)zone_name, (void)file, (void)line;
    return 0;
#endif
}

void api_profile_end(VfEngine*, uint64_t zone) {
#if defined(TRACY_ENABLE)
    TracyCZoneCtx ctx;
    ctx.id = static_cast<uint32_t>(zone >> 32);
    ctx.active = static_cast<int32_t>(zone & 0xffffffffu);
    ___tracy_emit_zone_end(ctx);
#else
    (void)zone;
#endif
}

void api_profile_plot(VfEngine*, VfStr name, double value) {
#if defined(TRACY_ENABLE)
    // Tracy keeps the name pointer: intern it so it lives for the whole process (NUL-terminated).
    const std::string_view stable = strings::get(strings::intern(to_view(name)));
    TracyPlot(stable.data(), value);
#else
    (void)name, (void)value;
#endif
}

// ---- memory ----

mem::Tag to_tag(uint32_t tag) {
    return tag < static_cast<uint32_t>(mem::Tag::Count) ? static_cast<mem::Tag>(tag) : mem::Tag::Game;
}

void* api_mem_alloc(size_t size, size_t align, uint32_t tag) {
    return mem::alloc(size, align, to_tag(tag));
}

void api_mem_free(void* ptr, size_t size, size_t, uint32_t tag) {
    mem::free(ptr, size, to_tag(tag));
}

// ---- strings ----

VfStringId api_string_intern(VfEngine*, VfStr s) {
    return strings::intern(to_view(s));
}

VfStr api_string_get(VfEngine*, VfStringId id) {
    return to_str(strings::get(id));
}

// ---- registration ----

VfResult api_system_register(VfEngine* e, const VfSystemDesc* desc, VfSystemId* out_id) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "system_register: engine and desc must not be NULL");
    }
    if (desc->struct_size < sizeof(VfSystemDesc)) {
        return fail(VF_ERR_ABI_MISMATCH, "system_register: VfSystemDesc.struct_size " +
                                             std::to_string(desc->struct_size) + " < " +
                                             std::to_string(sizeof(VfSystemDesc)));
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "system_register: systems can only be registered inside VfGameApi::init");
    }
    std::string error;
    const VfResult r = e->systems.add(*desc, kOwnerGame, out_id, &error);
    return r == VF_OK ? VF_OK : fail(r, std::move(error));
}

// ---- resources ----

VfResult api_resource_register(VfEngine* e, const VfTypeDesc* desc, const void* initial,
                               VfResourceId* out_id) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "resource_register: engine and desc must not be NULL");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "resource_register: resources can only be registered inside VfGameApi::init");
    }
    std::string error;
    const VfResult r = e->resources.add(*desc, initial, out_id, &error);
    return r == VF_OK ? VF_OK : fail(r, "resource_register: " + error);
}

VfResult api_resource_find(VfEngine* e, VfStr name, uint32_t expected_size, VfResourceId* out_id) {
    if (!e || !out_id) {
        return fail(VF_ERR_INVALID_ARG, "resource_find: engine and out_id must not be NULL");
    }
    const ResourceEntry* r = e->resources.find(to_view(name));
    if (!r) {
        return fail(VF_ERR_NOT_FOUND, "resource_find: no resource '" + std::string(to_view(name)) + "'");
    }
    if (r->type.size != expected_size) {
        return fail(VF_ERR_SCHEMA_MISMATCH, "resource_find: '" + r->type.name + "' has size " +
                                                std::to_string(r->type.size) + ", caller expects " +
                                                std::to_string(expected_size));
    }
    *out_id = r->id;
    return VF_OK;
}

VfResult api_resource_get(VfSystemCtx* ctx, VfResourceId id, void** out_ptr) {
    if (!ctx || !out_ptr) {
        return fail(VF_ERR_INVALID_ARG, "resource_get: ctx and out_ptr must not be NULL");
    }
    ResourceEntry* r = ctx->engine->resources.get(id);
    if (!r) {
        return fail(VF_ERR_INVALID_HANDLE, "resource_get: unknown resource id " + std::to_string(id));
    }
    *out_ptr = r->data; // valid until the system/command returns (rules/ffi.md: no stored pointers)
    return VF_OK;
}

// ---- commands ----

VfResult api_command_register(VfEngine* e, const VfCommandDesc* desc) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "command_register: engine and desc must not be NULL");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "command_register: commands can only be registered inside VfGameApi::init");
    }
    std::string error;
    const VfResult r = e->commands.add_game(*desc, kOwnerGame, &error);
    return r == VF_OK ? VF_OK : fail(r, "command_register: " + error);
}

VfResult queue_command(VfEngine* e, std::string name, std::string args_json) {
    if (e->pending_commands.size() >= kMaxPendingCommands) {
        return fail(VF_ERR_OUT_OF_MEMORY, "command_submit: pending command queue is full (" +
                                              std::to_string(kMaxPendingCommands) + ")");
    }
    e->pending_commands.push_back(PendingCommand{std::move(name), std::move(args_json)});
    return VF_OK;
}

VfResult api_command_submit_json(VfEngine* e, VfStr name, VfStr args_json) {
    if (!e) {
        return fail(VF_ERR_INVALID_ARG, "command_submit_json: engine must not be NULL");
    }
    if (!e->commands.find(to_view(name))) {
        return fail(VF_ERR_NOT_FOUND,
                    "command_submit_json: unknown command '" + std::string(to_view(name)) + "'");
    }
    const std::string_view json = to_view(args_json);
    return queue_command(e, std::string(to_view(name)), json.empty() ? std::string("{}") : std::string(json));
}

VfResult api_command_submit(VfEngine* e, VfStr name, const void* args) {
    if (!e || !args) {
        return fail(VF_ERR_INVALID_ARG, "command_submit: engine and args must not be NULL");
    }
    const CommandEntry* c = e->commands.find(to_view(name));
    if (!c || c->native) {
        return fail(VF_ERR_NOT_FOUND, "command_submit: no game command '" + std::string(to_view(name)) +
                                          "' (engine commands take JSON: use command_submit_json)");
    }
    JsonWriter w;
    reflect::encode_json(c->args, args, w); // queued as JSON: the dll may be reloaded before it runs
    return queue_command(e, c->name, w.take());
}

VfSystemCtx* api_cmd_ctx_as_system(VfCmdCtx* ctx) {
    return ctx ? &ctx->sys : nullptr;
}

// ---- JSON output of commands ----

void api_json_begin_object(VfJsonWriter* w) {
    w->json.begin_object();
}
void api_json_end_object(VfJsonWriter* w) {
    w->json.end_object();
}
void api_json_begin_array(VfJsonWriter* w) {
    w->json.begin_array();
}
void api_json_end_array(VfJsonWriter* w) {
    w->json.end_array();
}
void api_json_key(VfJsonWriter* w, VfStr key) {
    w->json.key(to_view(key));
}
void api_json_string(VfJsonWriter* w, VfStr v) {
    w->json.string(to_view(v));
}
void api_json_i64(VfJsonWriter* w, int64_t v) {
    w->json.i64(v);
}
void api_json_f64(VfJsonWriter* w, double v) {
    w->json.f64(v);
}
void api_json_bool(VfJsonWriter* w, bool v) {
    w->json.boolean(v);
}
void api_json_null(VfJsonWriter* w) {
    w->json.null();
}

void api_error_set(VfEngine*, VfStr message) {
    t_last_error.assign(to_view(message));
}

// ---- inside systems ----

uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

uint64_t api_ctx_rng_u64(VfSystemCtx* ctx, uint32_t stream) {
    // Counter-based: depends only on (world seed, system, stream, tick, call index) — deterministic
    // regardless of thread scheduling (docs/architecture/03-ecs-and-simulation.md, "Детерминизм").
    uint64_t h = splitmix64(ctx->engine->world_seed ^ ctx->rng_key);
    h = splitmix64(h ^ (static_cast<uint64_t>(stream) << 32));
    h = splitmix64(h ^ ctx->tick);
    return splitmix64(h ^ ctx->rng_counter++);
}

VfEngineApi make_api() {
    VfEngineApi a{}; // every entry not set below stays NULL = not implemented yet
    a.struct_size = sizeof(VfEngineApi);
    a.abi_major = VF_ABI_MAJOR;
    a.abi_minor = VF_ABI_MINOR;

    a.last_error = api_last_error;
    a.log = api_log;
    a.profile_begin = api_profile_begin;
    a.profile_end = api_profile_end;
    a.profile_plot = api_profile_plot;

    a.mem_alloc = api_mem_alloc;
    a.mem_free = api_mem_free;

    a.string_intern = api_string_intern;
    a.string_get = api_string_get;

    a.system_register = api_system_register;
    a.resource_register = api_resource_register;
    a.command_register = api_command_register;

    a.ctx_rng_u64 = api_ctx_rng_u64;
    a.resource_get = api_resource_get;

    a.command_submit = api_command_submit;
    a.command_submit_json = api_command_submit_json;
    a.cmd_ctx_as_system = api_cmd_ctx_as_system;

    a.json_begin_object = api_json_begin_object;
    a.json_end_object = api_json_end_object;
    a.json_begin_array = api_json_begin_array;
    a.json_end_array = api_json_end_array;
    a.json_key = api_json_key;
    a.json_string = api_json_string;
    a.json_i64 = api_json_i64;
    a.json_f64 = api_json_f64;
    a.json_bool = api_json_bool;
    a.json_null = api_json_null;

    // v0.2
    a.resource_find = api_resource_find;
    a.error_set = api_error_set;
    return a;
}

const VfEngineApi g_api = make_api();

} // namespace

const VfEngineApi* engine_api() {
    return &g_api;
}

void set_last_error(std::string_view message) {
    t_last_error.assign(message);
}

std::string last_error_copy() {
    return t_last_error;
}

const char* result_name(VfResult r) {
    switch (r) {
    case VF_OK:
        return "VF_OK";
    case VF_ERR_UNKNOWN:
        return "VF_ERR_UNKNOWN";
    case VF_ERR_INVALID_ARG:
        return "VF_ERR_INVALID_ARG";
    case VF_ERR_INVALID_HANDLE:
        return "VF_ERR_INVALID_HANDLE";
    case VF_ERR_WRONG_PHASE:
        return "VF_ERR_WRONG_PHASE";
    case VF_ERR_NOT_FOUND:
        return "VF_ERR_NOT_FOUND";
    case VF_ERR_ALREADY_EXISTS:
        return "VF_ERR_ALREADY_EXISTS";
    case VF_ERR_OUT_OF_MEMORY:
        return "VF_ERR_OUT_OF_MEMORY";
    case VF_ERR_BUFFER_TOO_SMALL:
        return "VF_ERR_BUFFER_TOO_SMALL";
    case VF_ERR_SCHEMA_MISMATCH:
        return "VF_ERR_SCHEMA_MISMATCH";
    case VF_ERR_ABI_MISMATCH:
        return "VF_ERR_ABI_MISMATCH";
    case VF_ERR_NOT_LOADED:
        return "VF_ERR_NOT_LOADED";
    case VF_ERR_CANCELLED:
        return "VF_ERR_CANCELLED";
    case VF_ERR_GAME_PANIC:
        return "VF_ERR_GAME_PANIC";
    case VF_ERR_VALIDATION:
        return "VF_ERR_VALIDATION";
    case VF_ERR_NOT_IMPLEMENTED:
        return "VF_ERR_NOT_IMPLEMENTED";
    default:
        return "VF_ERR_UNKNOWN";
    }
}

} // namespace vf::api
