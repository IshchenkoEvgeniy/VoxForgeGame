// Implementation of the VfEngineApi table (engine/include/vf/vf_api.h).
// Rules: docs/rules/ffi.md — validate everything, never throw, report details via last_error.
#include "api/engine_api.h"

#include "app/engine.h"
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

std::string_view to_view(VfStr s) { return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view(); }
VfStr to_str(std::string_view s) { return VfStr{s.data(), s.size()}; }

VfResult fail(VfResult code, std::string message) {
    t_last_error = std::move(message);
    return code;
}

// ---- diagnostics ----

VfStr api_last_error(VfEngine*) { return to_str(t_last_error); }

void api_log(VfEngine*, uint32_t level, VfStr module, VfStr file, uint32_t line, VfStr msg) {
    const auto lvl = static_cast<log::Level>(std::min<uint32_t>(level, VF_LOG_ERROR));
    log::write(lvl, to_view(module), to_view(file), line, to_view(msg));
}

uint64_t api_profile_begin(VfEngine*, VfStr zone_name, VfStr file, uint32_t line) {
#if defined(TRACY_ENABLE)
    const uint64_t srcloc =
        ___tracy_alloc_srcloc_name(line, file.ptr ? file.ptr : "", file.len, "", 0, zone_name.ptr ? zone_name.ptr : "",
                                   zone_name.len, 0);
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

void* api_mem_alloc(size_t size, size_t align, uint32_t tag) { return mem::alloc(size, align, to_tag(tag)); }

void api_mem_free(void* ptr, size_t size, size_t, uint32_t tag) { mem::free(ptr, size, to_tag(tag)); }

// ---- strings ----

VfStringId api_string_intern(VfEngine*, VfStr s) { return strings::intern(to_view(s)); }

VfStr api_string_get(VfEngine*, VfStringId id) { return to_str(strings::get(id)); }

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
        return fail(VF_ERR_WRONG_PHASE, "system_register: systems can only be registered inside VfGameApi::init");
    }
    std::string error;
    const VfResult r = e->systems.add(*desc, kOwnerGame, out_id, &error);
    return r == VF_OK ? VF_OK : fail(r, std::move(error));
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
    uint64_t h = splitmix64(ctx->engine->world_seed ^ ctx->system->name_hash);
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
    a.ctx_rng_u64 = api_ctx_rng_u64;
    return a;
}

const VfEngineApi g_api = make_api();

} // namespace

const VfEngineApi* engine_api() { return &g_api; }

void set_last_error(std::string_view message) { t_last_error.assign(message); }

} // namespace vf::api
