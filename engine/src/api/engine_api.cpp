// Implementation of the VfEngineApi table (engine/include/vf/vf_api.h).
// Rules: docs/rules/ffi.md — validate everything, never throw, report details via last_error.
#include "api/engine_api.h"

#include "app/engine.h"
#include "app/physics.h"
#include "app/weather.h"
#include "command/commands.h"
#include "core/log.h"
#include "core/memory.h"
#include "core/strings.h"
#include "voxel/volume.h"
#include "worldgen/sites.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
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
    if (SystemTask* t = current_task()) { // written after the wave, in task order (deterministic)
        t->logs.push_back(SystemTask::LogRecord{static_cast<u32>(lvl), std::string(to_view(module)),
                                                std::string(to_view(file)), std::string(to_view(msg)), line});
        return;
    }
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
    if (const std::string_view mode = to_view(desc->mode); !mode.empty() && !e->input.find_mode(mode)) {
        return fail(VF_ERR_NOT_FOUND, "system_register: system '" + std::string(to_view(desc->name)) +
                                          "': unknown mode '" + std::string(mode) +
                                          "' (define modes before systems)");
    }
    std::string error;
    const VfResult r = e->systems.add(*desc, kOwnerGame, e->world, e->resources, out_id, &error);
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
    // A system sees only the resources it declared (the scheduler orders systems by them);
    // engine-owned core:* resources are read-only and always visible; exclusive systems and
    // commands see everything.
    if (const SystemEntry* s = ctx->system;
        s && !(s->flags & VF_SYSTEM_FLAG_EXCLUSIVE) && !r->type.name.starts_with("core:")) {
        const bool declared = std::any_of(s->resources.begin(), s->resources.end(),
                                          [id](const VfResourceAccess& a) { return a.resource == id; });
        if (!declared) {
            return fail(VF_ERR_WRONG_PHASE, "resource_get: system '" + s->name +
                                                "' did not declare resource '" + r->type.name +
                                                "' (add it to the system's resources)");
        }
    }
    *out_ptr = r->data; // valid until the system/command returns (rules/ffi.md: no stored pointers)
    return VF_OK;
}

// ---- components and entities ----

constexpr uint32_t kMaxSpawnComponents = 31; // + the engine's entity tag = flecs FLECS_ID_DESC_MAX
constexpr uint32_t kMaxBatch = 1u << 24;     // sanity bound for one call

VfResult api_component_register(VfEngine* e, const VfTypeDesc* desc, VfComponentId* out_id) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "component_register: engine and desc must not be NULL");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "component_register: components can only be registered inside VfGameApi::init");
    }
    if (to_view(desc->name).starts_with("core:")) {
        return fail(VF_ERR_INVALID_ARG, "component_register: '" + std::string(to_view(desc->name)) +
                                            "': names of core: belong to the engine; its components "
                                            "are there without registration");
    }
    std::string error;
    const VfResult r = e->world.register_component(*desc, out_id, &error);
    return r == VF_OK ? VF_OK : fail(r, "component_register: " + error);
}

VfResult api_component_find(VfEngine* e, VfStr name, uint32_t expected_size, VfComponentId* out_id) {
    if (!e || !out_id) {
        return fail(VF_ERR_INVALID_ARG, "component_find: engine and out_id must not be NULL");
    }
    const ecs::ComponentEntry* c = e->world.find_component(to_view(name));
    if (!c) {
        return fail(VF_ERR_NOT_FOUND, "component_find: no component '" + std::string(to_view(name)) +
                                          "' (register it in Game::init with app.component)");
    }
    if (c->type.size != expected_size) {
        return fail(VF_ERR_SCHEMA_MISMATCH, "component_find: '" + c->type.name + "' has size " +
                                                std::to_string(c->type.size) + ", caller expects " +
                                                std::to_string(expected_size));
    }
    *out_id = c->id;
    return VF_OK;
}

// ---- events (v0.5) ----

VfResult api_event_register(VfEngine* e, const VfTypeDesc* desc, uint32_t capacity, VfEventId* out_id) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "event_register: engine and desc must not be NULL");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "event_register: events can only be registered inside VfGameApi::init");
    }
    if (to_view(desc->name).starts_with("core:")) {
        return fail(VF_ERR_INVALID_ARG,
                    "event_register: '" + std::string(to_view(desc->name)) + "' belongs to the engine");
    }
    std::string error;
    const VfResult r = e->events.add(*desc, capacity, out_id, &error);
    return r == VF_OK ? VF_OK : fail(r, "event_register: " + error);
}

VfResult api_event_find(VfEngine* e, VfStr name, uint32_t expected_size, VfEventId* out_id) {
    if (!e || !out_id) {
        return fail(VF_ERR_INVALID_ARG, "event_find: engine and out_id must not be NULL");
    }
    const EventChannel* c = e->events.find(to_view(name));
    if (!c) {
        return fail(VF_ERR_NOT_FOUND, "event_find: no event '" + std::string(to_view(name)) +
                                          "' (register it in Game::init with app.event)");
    }
    if (c->type.size != expected_size) {
        return fail(VF_ERR_SCHEMA_MISMATCH, "event_find: '" + c->type.name + "' has size " +
                                                std::to_string(c->type.size) + ", caller expects " +
                                                std::to_string(expected_size));
    }
    *out_id = c->id;
    return VF_OK;
}

EventChannel* find_event(const char* fn, VfSystemCtx* ctx, VfEventId id) {
    EventChannel* c = ctx->engine->events.get(id);
    if (!c) {
        fail(VF_ERR_INVALID_HANDLE, std::string(fn) + ": unknown event id " + std::to_string(id));
    }
    return c;
}

VfResult api_events_send(VfSystemCtx* ctx, VfEventId id, const void* data, uint32_t n) {
    if (!ctx || !ctx->engine) {
        return fail(VF_ERR_INVALID_ARG, "events_send: ctx must be a live system or command context");
    }
    EventChannel* c = find_event("events_send", ctx, id);
    if (!c) {
        return VF_ERR_INVALID_HANDLE;
    }
    if (n == 0) {
        return VF_OK;
    }
    if (!data && c->type.size > 0) {
        return fail(VF_ERR_INVALID_ARG, "events_send: data must not be NULL");
    }
    const usize bytes = static_cast<usize>(n) * c->type.size;
    if (ctx->system) {
        // A system: keep the events in the task until the sync point (merged in task order).
        SystemTask* t = current_task();
        if (!t || &t->ctx != ctx) {
            return fail(VF_ERR_WRONG_PHASE, "events_send: the system context is used outside its call");
        }
        u64 pending = n;
        for (const SystemTask::EventRecord& r : t->events) {
            pending += r.id == id ? r.n : 0;
        }
        if (pending > c->capacity) {
            return fail(VF_ERR_BUFFER_TOO_SMALL, "events_send: more than " + std::to_string(c->capacity) +
                                                     " '" + c->type.name +
                                                     "' events from one task (capacity per tick)");
        }
        const usize offset = t->event_data.size();
        if (bytes > 0) {
            const auto* src = static_cast<const u8*>(data);
            t->event_data.insert(t->event_data.end(), src, src + bytes);
        }
        t->events.push_back(SystemTask::EventRecord{id, n, offset});
        return VF_OK;
    }
    // A command (main thread, between phases): merge right away, as its own generation.
    ctx->engine->events.begin_merge(ctx->engine->tick);
    const u32 taken = ctx->engine->events.append(*c, data, n);
    ctx->engine->events.end_merge();
    return taken == n
               ? VF_OK
               : fail(VF_ERR_BUFFER_TOO_SMALL, "events_send: '" + c->type.name + "' is over capacity (" +
                                                   std::to_string(c->capacity) + " per tick)");
}

VfResult api_events_read(VfSystemCtx* ctx, VfEventId id, const void** out_data, uint32_t* out_count) {
    if (!ctx || !ctx->engine || !out_data || !out_count) {
        return fail(VF_ERR_INVALID_ARG, "events_read: ctx, out_data and out_count must not be NULL");
    }
    const EventChannel* c = find_event("events_read", ctx, id);
    if (!c) {
        return VF_ERR_INVALID_HANDLE;
    }
    // Systems see what was merged after their previous run; commands see everything retained.
    const u64 after = ctx->system ? ctx->system->events_after : 0;
    *out_data = ctx->engine->events.read(*c, after, out_count);
    return VF_OK;
}
// Common checks of the entity calls (context, batch size, entity array).
VfResult check_batch(const char* fn, VfSystemCtx* ctx, const void* entities, uint32_t n) {
    if (!ctx || !ctx->cmds) {
        return fail(VF_ERR_INVALID_ARG, std::string(fn) + ": ctx must be a live system or command context");
    }
    if (n > kMaxBatch) {
        return fail(VF_ERR_INVALID_ARG,
                    std::string(fn) + ": n = " + std::to_string(n) + " exceeds " + std::to_string(kMaxBatch));
    }
    if (n > 0 && !entities) {
        return fail(VF_ERR_INVALID_ARG, std::string(fn) + ": entities must not be NULL");
    }
    return VF_OK;
}

const ecs::ComponentEntry* find_comp(const char* fn, VfSystemCtx* ctx, VfComponentId comp) {
    const ecs::ComponentEntry* c = ctx->engine->world.component(comp);
    if (!c) {
        fail(VF_ERR_INVALID_HANDLE, std::string(fn) + ": unknown component id " + std::to_string(comp));
    }
    return c;
}

// A handle usable in a structural call: alive, or provisional from this context's buffer.
VfResult check_entities(const char* fn, VfSystemCtx* ctx, const VfEntity* entities, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        if (!ctx->engine->world.alive(entities[i]) && !ctx->cmds->owns(entities[i])) {
            return fail(VF_ERR_INVALID_HANDLE, std::string(fn) + ": entities[" + std::to_string(i) +
                                                   "] = " + std::to_string(entities[i]) + " is not alive");
        }
    }
    return VF_OK;
}

VfResult api_entities_spawn(VfSystemCtx* ctx, const VfComponentId* comps, uint32_t comp_count,
                            const void* const* comp_data, uint32_t n, VfEntity* out_entities) {
    if (const VfResult r = check_batch("entities_spawn", ctx, out_entities, n); r != VF_OK) {
        return r;
    }
    if (comp_count > kMaxSpawnComponents || (comp_count > 0 && !comps)) {
        return fail(VF_ERR_INVALID_ARG, "entities_spawn: comps must hold 0.." +
                                            std::to_string(kMaxSpawnComponents) + " component ids");
    }
    const ecs::ComponentEntry* entries[kMaxSpawnComponents];
    for (uint32_t i = 0; i < comp_count; ++i) {
        entries[i] = find_comp("entities_spawn", ctx, comps[i]);
        if (!entries[i]) {
            return VF_ERR_INVALID_HANDLE;
        }
        for (uint32_t k = 0; k < i; ++k) {
            if (comps[k] == comps[i]) {
                return fail(VF_ERR_INVALID_ARG,
                            "entities_spawn: component '" + entries[i]->type.name + "' is listed twice");
            }
        }
    }
    if (n > 0) {
        ctx->cmds->spawn(entries, comp_count, comp_data, n, out_entities);
    }
    return VF_OK;
}

VfResult api_entities_near(VfSystemCtx* ctx, const VfNearQuery* queries, uint32_t n,
                           const VfComponentId* with, uint32_t with_count, VfNearHit* out_hits,
                           uint32_t hit_capacity, uint32_t* out_counts) {
    constexpr uint32_t kMaxWith = 8;
    if (!ctx || !ctx->engine || (n > 0 && (!queries || !out_counts))) {
        return fail(VF_ERR_INVALID_ARG, "entities_near: ctx, queries and out_counts must not be NULL");
    }
    if (with_count > kMaxWith || (with_count > 0 && !with)) {
        return fail(VF_ERR_INVALID_ARG, "entities_near: with must hold 0..8 component ids");
    }
    const ecs::ComponentEntry* filter[kMaxWith];
    for (uint32_t i = 0; i < with_count; ++i) {
        filter[i] = find_comp("entities_near", ctx, with[i]);
        if (!filter[i]) {
            return VF_ERR_INVALID_HANDLE;
        }
    }
    uint64_t room = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (!(queries[i].radius >= 0 && queries[i].radius <= VF_NEAR_MAX_RADIUS)) {
            return fail(VF_ERR_INVALID_ARG,
                        "entities_near: queries[" + std::to_string(i) + "].radius must be 0..256");
        }
        room += queries[i].max;
    }
    if (room > hit_capacity || (room > 0 && !out_hits)) {
        return fail(VF_ERR_BUFFER_TOO_SMALL, "entities_near: the queries may give " + std::to_string(room) +
                                                 " hits, there is room for " + std::to_string(hit_capacity));
    }
    VfEngine& e = *ctx->engine;
    if (!ctx->system) { // a command: entities may have come or moved since the tick
        index_entities(e);
    }
    const auto accept = [&](VfEntity id) {
        return e.world.alive(id) &&
               std::all_of(filter, filter + with_count, [&](const auto* c) { return e.world.has(id, *c); });
    };
    for (uint32_t i = 0; i < n; ++i) {
        out_counts[i] = e.entities.index.near(queries[i], out_hits, accept);
        out_hits += queries[i].max;
    }
    return VF_OK;
}

VfResult api_entities_points(VfSystemCtx* ctx, const VfPointQuery* queries, uint32_t n, VfDVec3* out,
                             uint8_t* out_found) {
    if (!ctx || !ctx->engine || (n > 0 && (!queries || !out || !out_found))) {
        return fail(VF_ERR_INVALID_ARG, "entities_points: ctx and the arrays must not be NULL");
    }
    const EntityRuntime& r = ctx->engine->entities;
    if (const SystemEntry* s = ctx->system; s && !(s->flags & VF_SYSTEM_FLAG_EXCLUSIVE)) {
        for (const VfComponentId c : {r.transform, r.model, r.anim, r.anim_over, r.attach}) {
            if (!s->can_read(c)) {
                return fail(VF_ERR_WRONG_PHASE, "entities_points: system '" + s->name +
                                                    "' did not declare '" +
                                                    ctx->engine->world.component(c)->type.name +
                                                    "' (add Read/Write or a lookup term)");
            }
        }
    }
    if (n == 0) {
        return VF_OK;
    }
    const std::shared_ptr<PointFinder> finder = point_finder(*ctx->engine);
    for (uint32_t i = 0; i < n; ++i) {
        const VfVec3& o = queries[i].offset;
        if (!(std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z))) {
            return fail(VF_ERR_INVALID_ARG,
                        "entities_points: queries[" + std::to_string(i) + "].offset is not finite");
        }
        out_found[i] = find_point(*finder, queries[i], &out[i]) ? 1 : 0;
    }
    return VF_OK;
}

VfResult api_entities_by_number(VfSystemCtx* ctx, const uint64_t* numbers, uint32_t n,
                                VfEntity* out_entities) {
    if (!ctx || !ctx->engine || (n > 0 && (!numbers || !out_entities))) {
        return fail(VF_ERR_INVALID_ARG, "entities_by_number: ctx, numbers and out must not be NULL");
    }
    if (!ctx->system) {
        index_entities(*ctx->engine);
    }
    for (uint32_t i = 0; i < n; ++i) {
        out_entities[i] = entity_by_number(*ctx->engine, numbers[i]);
    }
    return VF_OK;
}

VfResult api_entities_destroy(VfSystemCtx* ctx, const VfEntity* entities, uint32_t n) {
    if (const VfResult r = check_batch("entities_destroy", ctx, entities, n); r != VF_OK) {
        return r;
    }
    if (n > 0) {
        ctx->cmds->destroy(entities, n); // dead entities are ignored: destroy is idempotent
    }
    return VF_OK;
}

VfResult api_components_set(VfSystemCtx* ctx, VfComponentId comp, const VfEntity* entities, const void* data,
                            uint32_t n) {
    if (const VfResult r = check_batch("components_set", ctx, entities, n); r != VF_OK) {
        return r;
    }
    const ecs::ComponentEntry* c = find_comp("components_set", ctx, comp);
    if (!c) {
        return VF_ERR_INVALID_HANDLE;
    }
    if (n > 0 && !c->tag && !data) {
        return fail(VF_ERR_INVALID_ARG, "components_set: data must not be NULL for '" + c->type.name + "'");
    }
    if (const VfResult r = check_entities("components_set", ctx, entities, n); r != VF_OK) {
        return r;
    }
    if (n > 0) {
        ctx->cmds->set(*c, entities, data, n);
    }
    return VF_OK;
}

VfResult api_components_remove(VfSystemCtx* ctx, VfComponentId comp, const VfEntity* entities, uint32_t n) {
    if (const VfResult r = check_batch("components_remove", ctx, entities, n); r != VF_OK) {
        return r;
    }
    const ecs::ComponentEntry* c = find_comp("components_remove", ctx, comp);
    if (!c) {
        return VF_ERR_INVALID_HANDLE;
    }
    if (const VfResult r = check_entities("components_remove", ctx, entities, n); r != VF_OK) {
        return r;
    }
    if (n > 0) {
        ctx->cmds->remove(*c, entities, n);
    }
    return VF_OK;
}

VfResult api_components_get(VfSystemCtx* ctx, VfComponentId comp, const VfEntity* entities, void* out_data,
                            uint8_t* out_present, uint32_t n) {
    if (const VfResult r = check_batch("components_get", ctx, entities, n); r != VF_OK) {
        return r;
    }
    const ecs::ComponentEntry* c = find_comp("components_get", ctx, comp);
    if (!c) {
        return VF_ERR_INVALID_HANDLE;
    }
    if (n > 0 && ((!c->tag && !out_data) || !out_present)) {
        return fail(VF_ERR_INVALID_ARG,
                    "components_get: out_present (and out_data for '" + c->type.name + "') must not be NULL");
    }
    // Data a parallel system writes in place may only be read by systems that declared it (then
    // the scheduler never runs them together). Tags carry no data: their presence changes only at
    // sync points, so reading them is always safe.
    if (const SystemEntry* s = ctx->system;
        s && !c->tag && !(s->flags & VF_SYSTEM_FLAG_EXCLUSIVE) && !s->can_read(comp)) {
        return fail(VF_ERR_WRONG_PHASE, "components_get: system '" + s->name + "' did not declare '" +
                                            c->type.name + "' (add Read/Write or a lookup term)");
    }
    // Reads the state as of the last sync point; buffered changes of this phase are not visible.
    const ecs::World& w = ctx->engine->world;
    for (uint32_t i = 0; i < n; ++i) {
        const bool present = w.alive(entities[i]) && w.has(entities[i], *c);
        out_present[i] = present ? 1 : 0;
        if (c->tag) {
            continue;
        }
        u8* dst = static_cast<u8*>(out_data) + static_cast<usize>(i) * c->type.size;
        if (present) {
            std::memcpy(dst, w.get(entities[i], *c), c->type.size);
        } else {
            std::memset(dst, 0, c->type.size);
        }
    }
    return VF_OK;
}

VfResult api_json_component(VfJsonWriter* w, VfComponentId comp, const void* data) {
    if (!w || !data) {
        return fail(VF_ERR_INVALID_ARG, "json_component: writer and data must not be NULL");
    }
    // The writer belongs to a command running on the main thread: its engine is not reachable from
    // here, so the component table comes from the writer's owner.
    if (!w->engine) {
        return fail(VF_ERR_INVALID_ARG, "json_component: writer is not bound to an engine");
    }
    const ecs::ComponentEntry* c = w->engine->world.component(comp);
    if (!c) {
        return fail(VF_ERR_INVALID_HANDLE, "json_component: unknown component id " + std::to_string(comp));
    }
    reflect::encode_json(c->type, data, w->json);
    return VF_OK;
}

// ---- voxels (docs/architecture/04, ADR-041) ----

constexpr float kMaxRayDistance = 4096.0f;
constexpr usize kMaxTaskEdits = usize{1} << 24;

world::ChannelStorage to_storage(uint32_t s) {
    switch (s) {
    case VF_CHANNEL_STORAGE_DENSE:
        return world::ChannelStorage::Dense;
    case VF_CHANNEL_STORAGE_SPARSE:
        return world::ChannelStorage::Sparse;
    case VF_CHANNEL_STORAGE_BITSET:
        return world::ChannelStorage::Bitset;
    default:
        return world::ChannelStorage::Paletted;
    }
}

VfResult api_channel_register(VfEngine* e, const VfChannelDesc* desc, VfChannelId* out_id) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "channel_register: engine and desc must not be NULL");
    }
    if (desc->struct_size < sizeof(VfChannelDesc)) {
        return fail(VF_ERR_ABI_MISMATCH, "channel_register: VfChannelDesc.struct_size is too small");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "channel_register: channels can only be registered inside VfGameApi::init");
    }
    world::ChannelDesc d;
    d.name = std::string(to_view(desc->name));
    d.bits = desc->element_bits;
    d.storage = to_storage(desc->storage);
    d.derived = desc->persistence == VF_CHANNEL_DERIVED;
    d.default_value = desc->default_value;
    d.doc = std::string(to_view(desc->doc));
    if (d.name.starts_with("core:")) {
        return fail(VF_ERR_INVALID_ARG, "channel_register: '" + d.name + "': core:* belongs to the engine");
    }
    if (desc->storage < VF_CHANNEL_STORAGE_PALETTED || desc->storage > VF_CHANNEL_STORAGE_BITSET ||
        (desc->persistence != VF_CHANNEL_AUTHORITATIVE && desc->persistence != VF_CHANNEL_DERIVED)) {
        return fail(VF_ERR_INVALID_ARG,
                    "channel_register: '" + d.name + "': unknown storage or persistence value");
    }
    std::string error;
    world::ChannelId id = 0;
    if (!e->voxels.channels.add(d, &id, &error)) {
        return fail(VF_ERR_INVALID_ARG, "channel_register: " + error);
    }
    if (out_id) {
        *out_id = id;
    }
    return VF_OK;
}

VfResult api_voxel_subscribe(VfEngine* e, const VfVoxelSubscriptionDesc* desc) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "voxel_subscribe: engine and desc must not be NULL");
    }
    if (desc->struct_size < sizeof(VfVoxelSubscriptionDesc)) {
        return fail(VF_ERR_ABI_MISMATCH, "voxel_subscribe: VfVoxelSubscriptionDesc.struct_size is too small");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE, "voxel_subscribe: only inside VfGameApi::init");
    }
    std::string error;
    const VfResult r = e->systems.add_voxel_subscription(*desc, kOwnerGame, e->voxels.channels, &error);
    return r == VF_OK ? VF_OK : fail(r, "voxel_subscribe: " + error);
}

VfResult api_voxel_state_lookup(VfEngine* e, VfStr name, VfVoxelState* out) {
    if (!e || !out) {
        return fail(VF_ERR_INVALID_ARG, "voxel_state_lookup: engine and out must not be NULL");
    }
    world::VoxelState s = 0;
    std::string error;
    if (!e->voxels.registry.find_state(to_view(name), &s, &error)) {
        return fail(VF_ERR_NOT_FOUND, "voxel_state_lookup: " + error);
    }
    *out = s;
    return VF_OK;
}

VfResult api_registry_lookup(VfEngine* e, VfStr registry, VfStr name, uint32_t* out_id) {
    if (!e || !out_id) {
        return fail(VF_ERR_INVALID_ARG, "registry_lookup: engine and out_id must not be NULL");
    }
    const std::string_view reg = to_view(registry);
    if (reg == "voxel_states") {
        return api_voxel_state_lookup(e, name, out_id);
    }
    if (reg != "channels") {
        return fail(VF_ERR_NOT_FOUND, "registry_lookup: unknown registry '" + std::string(reg) +
                                          "' (known: channels, voxel_states)");
    }
    if (!e->voxels.channels.find(to_view(name), out_id)) {
        return fail(VF_ERR_NOT_FOUND, "registry_lookup: no channel '" + std::string(to_view(name)) +
                                          "' (register it in Game::init with app.channel)");
    }
    return VF_OK;
}

// Context, declared access and channel of a voxel call.
VfResult check_voxels(const char* fn, VfSystemCtx* ctx, VfChannelId channel, bool edit) {
    if (!ctx || !ctx->engine) {
        return fail(VF_ERR_INVALID_ARG, std::string(fn) + ": ctx must be a live system or command context");
    }
    const uint32_t allowed =
        edit ? VF_SYSTEM_FLAG_VOXEL_EDIT | VF_SYSTEM_FLAG_EXCLUSIVE
             : VF_SYSTEM_FLAG_VOXEL_EDIT | VF_SYSTEM_FLAG_EXCLUSIVE | VF_SYSTEM_FLAG_VOXEL_READ;
    if (const SystemEntry* s = ctx->system; s && !(s->flags & allowed)) {
        return fail(VF_ERR_WRONG_PHASE, std::string(fn) + ": system '" + s->name +
                                            "' did not declare voxel " +
                                            (edit ? "edits (.voxels_mut())" : "access (.voxels())"));
    }
    if (channel >= ctx->engine->voxels.channels.count()) {
        return fail(VF_ERR_INVALID_HANDLE,
                    std::string(fn) + ": unknown channel id " + std::to_string(channel));
    }
    return VF_OK;
}

VfResult api_voxels_read_box(VfSystemCtx* ctx, VfIBox box, VfChannelId channel, uint32_t* out,
                             size_t out_count) {
    if (const VfResult r = check_voxels("voxels_read_box", ctx, channel, false); r != VF_OK) {
        return r;
    }
    IBox b;
    std::string error;
    if (!voxel_box(box, kMaxVoxelRead, &b, &error)) {
        return fail(VF_ERR_INVALID_ARG, "voxels_read_box: " + error);
    }
    if (b.empty()) {
        return VF_OK;
    }
    if (!out || out_count < static_cast<usize>(b.volume())) {
        return fail(VF_ERR_BUFFER_TOO_SMALL, "voxels_read_box: the box has " + std::to_string(b.volume()) +
                                                 " voxels, the buffer holds " + std::to_string(out_count));
    }
    return ctx->engine->voxels.world.read_box(b, channel, out)
               ? VF_OK
               : fail(VF_ERR_NOT_LOADED,
                      "voxels_read_box: a part of the box is not loaded (read as default)");
}

VfResult api_voxels_read_points(VfSystemCtx* ctx, VfChannelId channel, const VfIVec3* pos, uint32_t* out,
                                uint32_t n) {
    if (const VfResult r = check_voxels("voxels_read_points", ctx, channel, false); r != VF_OK) {
        return r;
    }
    if (n > 0 && (!pos || !out)) {
        return fail(VF_ERR_INVALID_ARG, "voxels_read_points: pos and out must not be NULL");
    }
    const VoxelRuntime& v = ctx->engine->voxels;
    bool loaded = true;
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = v.channels[channel].default_value;
        loaded = v.world.get({pos[i].x, pos[i].y, pos[i].z}, channel, &out[i]) && loaded;
    }
    return loaded
               ? VF_OK
               : fail(VF_ERR_NOT_LOADED, "voxels_read_points: some points are not loaded (read as default)");
}

VfResult api_voxels_light(VfSystemCtx* ctx, const VfIVec3* pos, VfLight* out, uint32_t n) {
    if (const VfResult r = check_voxels("voxels_light", ctx, world::kBlocks, false); r != VF_OK) {
        return r;
    }
    if (n > 0 && (!pos || !out)) {
        return fail(VF_ERR_INVALID_ARG, "voxels_light: pos and out must not be NULL");
    }
    if (n == 0) {
        return VF_OK;
    }
    const VoxelRuntime& v = ctx->engine->voxels;
    world::LightProbe probe(v.world, v.light);
    bool loaded = true;
    for (uint32_t i = 0; i < n; ++i) {
        u8 l[4];
        loaded = probe.read({pos[i].x, pos[i].y, pos[i].z}, l) && loaded;
        out[i] = {l[0], l[1], l[2], l[3]};
    }
    return loaded ? VF_OK
                  : fail(VF_ERR_NOT_LOADED, "voxels_light: some points are not loaded (read as dark)");
}

VfResult api_voxels_weather(VfSystemCtx* ctx, const VfIVec3* pos, VfWeatherAt* out, uint32_t n) {
    if (const VfResult r = check_voxels("voxels_weather", ctx, world::kBlocks, false); r != VF_OK) {
        return r;
    }
    if (n > 0 && (!pos || !out)) {
        return fail(VF_ERR_INVALID_ARG, "voxels_weather: pos and out must not be NULL");
    }
    bool loaded = true;
    for (uint32_t i = 0; i < n; ++i) {
        const IVec3 at{pos[i].x, pos[i].y, pos[i].z};
        out[i] = weather_at(*ctx->engine, at);
        loaded = ctx->engine->voxels.world.find_chunk(world::VoxelWorld::chunk_of(at)).valid() && loaded;
    }
    return loaded ? VF_OK
                  : fail(VF_ERR_NOT_LOADED, "voxels_weather: some points are not loaded (read as dry)");
}

VfResult api_voxels_biomes(VfEngine* e, const VfIVec3* pos, VfStringId* out, uint32_t n) {
    if (!e || (n > 0 && (!pos || !out))) {
        return fail(VF_ERR_INVALID_ARG, "voxels_biomes: e, pos and out must not be NULL");
    }
    const worldgen::Terrain* t = e->voxels.streamer.terrain();
    for (uint32_t i = 0; i < n; ++i) {
        const i32 b = t ? worldgen::biome_at(*t, e->voxels.streamer.seed(), pos[i].x, pos[i].z) : -1;
        out[i] = b < 0 ? 0 : strings::intern(t->biomes[static_cast<usize>(b)].name);
    }
    return VF_OK;
}

VfResult apply_now(const char* fn, VfSystemCtx* ctx, const world::EditBuffer& edits) {
    const world::EditBuffer* list[] = {&edits};
    const world::EditStats stats = apply_voxel_edits(*ctx->engine, list);
    return stats.not_loaded == 0
               ? VF_OK
               : fail(VF_ERR_NOT_LOADED, std::string(fn) + ": " + std::to_string(stats.not_loaded) +
                                             " voxels are not loaded and were skipped");
}

VfResult api_voxels_edit(VfSystemCtx* ctx, const VfVoxelEdit* edits, uint32_t n) {
    static_assert(sizeof(world::VoxelEdit) == sizeof(VfVoxelEdit) &&
                  offsetof(world::VoxelEdit, channel) == offsetof(VfVoxelEdit, channel) &&
                  offsetof(world::VoxelEdit, value) == offsetof(VfVoxelEdit, value));
    if (const VfResult r = check_voxels("voxels_edit", ctx, world::kBlocks, true); r != VF_OK) {
        return r;
    }
    if (n == 0) {
        return VF_OK;
    }
    if (!edits || n > kMaxBatch) {
        return fail(VF_ERR_INVALID_ARG,
                    "voxels_edit: edits must hold up to " + std::to_string(kMaxBatch) + " edits");
    }
    const VoxelRuntime& v = ctx->engine->voxels;
    std::string error;
    for (uint32_t i = 0; i < n; ++i) { // all or nothing: a bad edit is a bug of the caller
        const VfVoxelEdit& ed = edits[i];
        if (ed.channel >= v.channels.count()) {
            error = "unknown channel id " + std::to_string(ed.channel);
        } else if (!voxel::in_range({ed.pos.x, ed.pos.y, ed.pos.z})) {
            error = "the position is out of range";
        } else if (check_voxel_value(v, ed.channel, ed.value, &error)) {
            continue;
        }
        return fail(VF_ERR_INVALID_ARG, "voxels_edit: edits[" + std::to_string(i) + "]: " + error);
    }
    const auto* list = reinterpret_cast<const world::VoxelEdit*>(edits);
    if (!ctx->voxel_edits) {
        world::EditBuffer now;
        now.add(list, n);
        return apply_now("voxels_edit", ctx, now);
    }
    if (ctx->voxel_edits->size() + n > kMaxTaskEdits) {
        return fail(VF_ERR_OUT_OF_MEMORY, "voxels_edit: too many edits from one system call");
    }
    ctx->voxel_edits->add(list, n);
    return VF_OK;
}

VfResult api_voxels_fill_box(VfSystemCtx* ctx, VfIBox box, VfChannelId channel, uint32_t value) {
    if (const VfResult r = check_voxels("voxels_fill_box", ctx, channel, true); r != VF_OK) {
        return r;
    }
    world::BoxEdit edit{{}, channel, value};
    std::string error;
    if (!voxel_box(box, kMaxVoxelFill, &edit.box, &error) ||
        !check_voxel_value(ctx->engine->voxels, channel, value, &error)) {
        return fail(VF_ERR_INVALID_ARG, "voxels_fill_box: " + error);
    }
    if (!ctx->voxel_edits) {
        world::EditBuffer now;
        now.fill(edit);
        return apply_now("voxels_fill_box", ctx, now);
    }
    if (ctx->voxel_edits->size() >= kMaxTaskEdits) {
        return fail(VF_ERR_OUT_OF_MEMORY, "voxels_fill_box: too many edits from one system call");
    }
    ctx->voxel_edits->fill(edit);
    return VF_OK;
}

VfResult api_voxels_raycast(VfSystemCtx* ctx, const VfDVec3* origins, const VfVec3* dirs,
                            const float* max_dist, uint32_t n, VfIVec3* out_pos, uint8_t* out_face,
                            uint8_t* out_hit) {
    if (const VfResult r = check_voxels("voxels_raycast", ctx, world::kBlocks, false); r != VF_OK) {
        return r;
    }
    if (n > 0 && (!origins || !dirs || !max_dist || !out_pos || !out_face || !out_hit)) {
        return fail(VF_ERR_INVALID_ARG, "voxels_raycast: arrays must not be NULL");
    }
    const VoxelRuntime& v = ctx->engine->voxels;
    for (uint32_t i = 0; i < n; ++i) {
        const double o[3] = {origins[i].x, origins[i].y, origins[i].z};
        const double d[3] = {dirs[i].x, dirs[i].y, dirs[i].z};
        bool ok = max_dist[i] >= 0 && max_dist[i] <= kMaxRayDistance;
        for (int a = 0; a < 3; ++a) { // also false for NaN
            ok = ok && std::fabs(o[a]) < voxel::kCoordLimit && std::isfinite(d[a]);
        }
        if (!ok) {
            return fail(VF_ERR_INVALID_ARG,
                        "voxels_raycast: ray " + std::to_string(i) +
                            ": origin or direction out of range, or max_dist not in 0..4096");
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        const double o[3] = {origins[i].x, origins[i].y, origins[i].z};
        const double d[3] = {dirs[i].x, dirs[i].y, dirs[i].z};
        world::VoxelRayHit hit;
        out_hit[i] = world::raycast(v.world, v.registry, o, d, max_dist[i], &hit) ? 1 : 0;
        out_pos[i] = VfIVec3{hit.voxel.x, hit.voxel.y, hit.voxel.z};
        out_face[i] = static_cast<uint8_t>(hit.face);
    }
    return VF_OK;
}

// ---- bodies, input, modes ----

VfResult api_rays_cast(VfSystemCtx* ctx, const VfRayQuery* queries, uint32_t n, VfRayHit* out_hits) {
    if (const VfResult r = check_voxels("rays_cast", ctx, world::kBlocks, false); r != VF_OK) {
        return r;
    }
    if (n > 0 && (!queries || !out_hits)) {
        return fail(VF_ERR_INVALID_ARG, "rays_cast: queries and out_hits must not be NULL");
    }
    for (uint32_t i = 0; i < n; ++i) {
        const VfRayQuery& q = queries[i];
        const double limit = voxel::kCoordLimit;
        const float len = q.dir.x * q.dir.x + q.dir.y * q.dir.y + q.dir.z * q.dir.z;
        if (!(std::fabs(q.origin.x) < limit && std::fabs(q.origin.y) < limit &&
              std::fabs(q.origin.z) < limit && std::isfinite(len) && len > 0 && q.max >= 0 &&
              q.max <= VF_RAY_MAX_DISTANCE)) {
            return fail(VF_ERR_INVALID_ARG,
                        "rays_cast: ray " + std::to_string(i) +
                            ": origin out of range, dir is zero or not finite, or max not in 0..256");
        }
    }
    if (!ctx->system) { // a command: entities may have moved since the tick
        index_entities(*ctx->engine);
    }
    for (uint32_t i = 0; i < n; ++i) {
        cast_ray(*ctx->engine, queries[i], &out_hits[i]);
    }
    return VF_OK;
}

VfResult api_mode_define(VfEngine* e, const VfModeDesc* desc) {
    if (!e || !desc || desc->struct_size < sizeof(VfModeDesc)) {
        return fail(VF_ERR_INVALID_ARG, "mode_define: engine and desc must be valid");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE, "mode_define: modes can only be defined inside VfGameApi::init");
    }
    std::string error;
    return e->input.define_mode(*desc, &error) ? VF_OK : fail(VF_ERR_INVALID_ARG, "mode_define: " + error);
}

VfResult api_action_register(VfEngine* e, const VfActionDesc* desc) {
    if (!e || !desc || desc->struct_size < sizeof(VfActionDesc)) {
        return fail(VF_ERR_INVALID_ARG, "action_register: engine and desc must be valid");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE,
                    "action_register: actions can only be registered inside VfGameApi::init");
    }
    std::string error;
    return e->input.add_action(*desc, &error) ? VF_OK : fail(VF_ERR_INVALID_ARG, "action_register: " + error);
}

VfResult api_input_read(VfSystemCtx* ctx, const VfActionState** out_actions, uint32_t* out_count) {
    if (!ctx || !out_actions || !out_count) {
        return fail(VF_ERR_INVALID_ARG, "input_read: arguments must not be NULL");
    }
    const std::vector<VfActionState>& s = ctx->engine->input.states();
    *out_actions = s.data();
    *out_count = static_cast<uint32_t>(s.size());
    return VF_OK;
}

// ---- tables of the game ----

VfResult api_content_schema_register(VfEngine* e, VfStr kind, const VfTypeDesc* desc) {
    if (!e || !desc) {
        return fail(VF_ERR_INVALID_ARG, "content_schema_register: engine and desc must not be NULL");
    }
    if (!e->registration_open) {
        return fail(VF_ERR_WRONG_PHASE, "content_schema_register: only inside VfGameApi::init");
    }
    std::string error;
    const VfResult r = e->content.define(to_view(kind), *desc, &error);
    return r == VF_OK ? VF_OK : fail(r, "content_schema_register: " + error);
}

VfResult api_voxels_info(VfEngine* e, const uint32_t* states, uint32_t n, VfVoxelInfo* out) {
    if (!e || (n != 0 && (!states || !out))) {
        return fail(VF_ERR_INVALID_ARG, "voxels_info: arguments must not be NULL");
    }
    const vf::world::VoxelRegistry& r = e->voxels.registry;
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = {};
        if (states[i] >= r.state_count()) {
            continue;
        }
        const auto state = static_cast<vf::world::VoxelState>(states[i]);
        const vf::world::VoxelType& t = r.type_of(state);
        const vf::u8 f = r.flags(state);
        out[i].kind = vf::strings::intern(t.name);
        out[i].hardness = t.hardness;
        out[i].flags = ((f & vf::world::kVoxelSolid) != 0 ? VF_VOXEL_SOLID : 0u) |
                       ((f & vf::world::kVoxelFluid) != 0 ? VF_VOXEL_FLUID : 0u) |
                       (!t.behavior.interact.empty() ? VF_VOXEL_USE : 0u);
    }
    return VF_OK;
}

VfResult api_blueprint_read(VfEngine* e, VfStr name, uint32_t turns, VfIVec3* out_size, int32_t* out_ground,
                            uint32_t* out_states, size_t out_len) {
    if (!e || !out_size || !out_ground) {
        return fail(VF_ERR_INVALID_ARG, "blueprint_read: arguments must not be NULL");
    }
    const vf::world::Blueprint* b = e->voxels.find_blueprint(to_view(name));
    if (!b) {
        return fail(VF_ERR_NOT_FOUND,
                    "blueprint_read: unknown blueprint '" + std::string(to_view(name)) + "'");
    }
    const vf::IVec3 size = b->turned_size(turns);
    *out_size = {size.x, size.y, size.z};
    *out_ground = b->ground;
    if (!out_states) {
        return VF_OK;
    }
    if (out_len < b->cells.size()) {
        return fail(VF_ERR_BUFFER_TOO_SMALL, "blueprint_read: out_states is too small");
    }
    for (vf::i32 y = 0; y < size.y; ++y) {
        for (vf::i32 z = 0; z < size.z; ++z) {
            for (vf::i32 x = 0; x < size.x; ++x) {
                const uint32_t s = b->at(b->source_pos({x, y, z}, turns));
                *out_states++ = s == vf::world::Blueprint::kKeep
                                    ? VF_BLUEPRINT_KEEP
                                    : e->voxels.turns.turn(static_cast<vf::world::VoxelState>(s), turns);
            }
        }
    }
    return VF_OK;
}

VfResult api_site_markers(VfEngine* e, VfIBox box, VfSiteMarker* out, uint32_t max, uint32_t* out_count) {
    if (!e || !out_count || (max != 0 && !out)) {
        return fail(VF_ERR_INVALID_ARG, "site_markers: arguments must not be NULL");
    }
    *out_count = 0;
    vf::IBox area;
    std::string error;
    if (!vf::voxel_box(box, INT64_MAX, &area, &error)) {
        return fail(VF_ERR_INVALID_ARG, "site_markers: " + error);
    }
    const vf::worldgen::Terrain* t = e->voxels.streamer.terrain();
    if (area.empty() || !t || t->sites.empty()) {
        return VF_OK;
    }
    if (area.size().x > 4096 || area.size().z > 4096) {
        return fail(VF_ERR_INVALID_ARG, "site_markers: the box is wider than 4096 voxels");
    }
    std::vector<vf::worldgen::SiteMarker> found;
    vf::worldgen::site_markers(*t, e->voxels.streamer.seed(), area, &found);
    *out_count = static_cast<uint32_t>(found.size());
    if (found.size() > max) {
        return max == 0 && !out ? VF_ERR_BUFFER_TOO_SMALL
                                : fail(VF_ERR_BUFFER_TOO_SMALL, "site_markers: more markers than fit");
    }
    for (const vf::worldgen::SiteMarker& m : found) {
        *out++ = {vf::strings::intern(*m.name),
                  vf::strings::intern(*m.site),
                  {m.pos.x, m.pos.y, m.pos.z},
                  static_cast<uint32_t>(m.facing)};
    }
    return VF_OK;
}

VfResult api_content_rows(VfEngine* e, VfStr kind, uint32_t expected_size, const void** out_rows,
                          const VfStringId** out_names, uint32_t* out_count) {
    if (!e || !out_rows || !out_names || !out_count) {
        return fail(VF_ERR_INVALID_ARG, "content_rows: arguments must not be NULL");
    }
    const ContentTable* t = e->content.find(to_view(kind));
    if (!t) {
        return fail(VF_ERR_NOT_FOUND, "content_rows: the game declared no content '" +
                                          std::string(to_view(kind)) + "' (app.content in Game::init)");
    }
    if (t->type.size != expected_size) {
        return fail(VF_ERR_SCHEMA_MISMATCH, "content_rows: a row of '" + t->kind + "' has size " +
                                                std::to_string(t->type.size) + ", caller expects " +
                                                std::to_string(expected_size));
    }
    *out_rows = t->data.data();
    *out_names = t->names.data();
    *out_count = static_cast<uint32_t>(t->names.size());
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
    if (SystemTask* t = current_task()) {
        // From a system task: kept in the task and queued at the sync point in task order, so the
        // order of commands does not depend on threads.
        if (t->submitted.size() >= kMaxPendingCommands) {
            return fail(VF_ERR_OUT_OF_MEMORY, "command_submit: too many commands from one system call (" +
                                                  std::to_string(kMaxPendingCommands) + ")");
        }
        t->submitted.push_back(PendingCommand{std::move(name), std::move(args_json)});
        return VF_OK;
    }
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

// ---- jobs ----

VfJobHandle api_job_spawn(VfEngine* e, uint32_t priority, VfJobFn fn, void* user) {
    if (!e || !fn) {
        fail(VF_ERR_INVALID_ARG, "job_spawn: engine and fn must not be NULL");
        return 0;
    }
    return e->jobs.spawn(priority, fn, user);
}

void api_job_wait(VfEngine* e, VfJobHandle h) {
    if (e) {
        e->jobs.wait(h);
    }
}

void api_parallel_for(VfSystemCtx* ctx, uint32_t count, uint32_t grain, VfParallelForFn fn, void* user) {
    if (!ctx || !fn) {
        fail(VF_ERR_INVALID_ARG, "parallel_for: ctx and fn must not be NULL");
        return;
    }
    ctx->engine->jobs.parallel_for(count, grain, fn, user);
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

    a.component_register = api_component_register;

    a.ctx_rng_u64 = api_ctx_rng_u64;
    a.job_spawn = api_job_spawn;
    a.job_wait = api_job_wait;
    a.parallel_for = api_parallel_for;
    a.resource_get = api_resource_get;

    a.entities_spawn = api_entities_spawn;
    a.entities_destroy = api_entities_destroy;
    a.components_set = api_components_set;
    a.components_remove = api_components_remove;
    a.components_get = api_components_get;

    a.channel_register = api_channel_register;
    a.voxel_subscribe = api_voxel_subscribe;
    a.voxel_state_lookup = api_voxel_state_lookup;
    a.registry_lookup = api_registry_lookup;
    a.voxels_read_box = api_voxels_read_box;
    a.voxels_read_points = api_voxels_read_points;
    a.voxels_edit = api_voxels_edit;
    a.voxels_fill_box = api_voxels_fill_box;
    a.voxels_raycast = api_voxels_raycast;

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
    a.json_component = api_json_component;

    // v0.2
    a.resource_find = api_resource_find;
    a.error_set = api_error_set;

    // v0.3
    a.component_find = api_component_find;

    // v0.5
    a.event_register = api_event_register;
    a.event_find = api_event_find;
    a.events_send = api_events_send;
    a.events_read = api_events_read;

    // v0.7
    a.entities_near = api_entities_near;
    a.entities_by_number = api_entities_by_number;

    // v0.8
    a.rays_cast = api_rays_cast;
    a.mode_define = api_mode_define;
    a.action_register = api_action_register;
    a.input_read = api_input_read;

    // v0.11
    a.content_schema_register = api_content_schema_register;
    a.content_rows = api_content_rows;
    a.voxels_info = api_voxels_info;

    // v0.16
    a.voxels_light = api_voxels_light;

    // v0.19
    a.blueprint_read = api_blueprint_read;
    a.site_markers = api_site_markers;

    // v0.20
    a.voxels_weather = api_voxels_weather;
    a.voxels_biomes = api_voxels_biomes;

    // v0.23
    a.entities_points = api_entities_points;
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
