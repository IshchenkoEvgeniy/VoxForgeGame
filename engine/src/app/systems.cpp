#include "app/systems.h"

#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"

#include <algorithm>

namespace vf {
namespace {

std::string_view to_view(VfStr s) {
    return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view();
}

u64 fnv1a(std::string_view s) {
    u64 h = 0xcbf29ce484222325ull;
    for (char c : s) {
        h = (h ^ static_cast<u8>(c)) * 0x100000001b3ull;
    }
    return h;
}

bool valid_name(std::string_view name) {
    // "namespace:snake_name" (docs/rules/rust.md)
    const usize colon = name.find(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= name.size()) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ':';
    });
}

} // namespace

VfResult SystemRegistry::add(const VfSystemDesc& desc, u32 owner, VfSystemId* out_id, std::string* error) {
    const std::string_view name = to_view(desc.name);
    if (!valid_name(name)) {
        *error = "system name '" + std::string(name) + "' must look like 'namespace:snake_name'";
        return VF_ERR_INVALID_ARG;
    }
    if (!desc.fn) {
        *error = "system '" + std::string(name) + "': fn is NULL";
        return VF_ERR_INVALID_ARG;
    }
    if (desc.phase < VF_PHASE_BEGIN_TICK || desc.phase > VF_PHASE_END_TICK) {
        *error = "system '" + std::string(name) + "': unknown phase " + std::to_string(desc.phase);
        return VF_ERR_INVALID_ARG;
    }
    if (desc.term_count != 0 || desc.resource_count != 0) {
        *error = "system '" + std::string(name) +
                 "': component terms and resources are not implemented yet (roadmap phase 2)";
        return VF_ERR_NOT_IMPLEMENTED;
    }
    for (const SystemEntry& s : m_systems) {
        if (s.name == name) {
            *error = "system '" + std::string(name) + "' is already registered";
            return VF_ERR_ALREADY_EXISTS;
        }
    }
    SystemEntry& e = m_systems.emplace_back();
    e.id = m_next_id++;
    e.name = std::string(name);
    e.name_hash = fnv1a(name);
    e.phase = desc.phase;
    e.every_n_ticks = desc.every_n_ticks == 0 ? 1 : desc.every_n_ticks;
    e.fn = desc.fn;
    e.user = desc.user;
    e.owner = owner;
    if (out_id) {
        *out_id = e.id;
    }
    return VF_OK;
}

void SystemRegistry::remove_owner(u32 owner) {
    std::erase_if(m_systems, [owner](const SystemEntry& s) { return s.owner == owner; });
}

void SystemRegistry::run_phase(VfEngine& engine, VfPhaseId phase, u64 tick, float dt) {
    for (SystemEntry& s : m_systems) {
        if (!s.enabled || s.phase != phase || tick % s.every_n_ticks != 0) {
            continue;
        }
        ZoneScopedN("system");
        ZoneName(s.name.data(), s.name.size());

        VfSystemCtx ctx;
        ctx.engine = &engine;
        ctx.rng_key = s.name_hash;
        ctx.tick = tick;
        VfIter it{};
        it.tick = tick;
        it.dt = dt;

        const VfResult r = s.fn(&ctx, &it, s.user);
        if (r == VF_ERR_GAME_PANIC) {
            s.enabled = false;
            VF_ERROR("systems", "system '{}' panicked and is disabled until the game is reloaded", s.name);
        } else if (r != VF_OK) {
            VF_WARN("systems", "system '{}' returned error {}", s.name, r);
        }
    }
}

} // namespace vf
