#include "app/systems.h"

#include "app/engine.h"
#include "app/resources.h"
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

bool column_access(u32 access) {
    return access == VF_ACCESS_READ || access == VF_ACCESS_WRITE || access == VF_ACCESS_OPTIONAL_READ ||
           access == VF_ACCESS_OPTIONAL_WRITE;
}

constexpr u32 kKnownFlags = VF_SYSTEM_FLAG_MAIN_THREAD | VF_SYSTEM_FLAG_EXCLUSIVE |
                            VF_SYSTEM_FLAG_VOXEL_READ | VF_SYSTEM_FLAG_VOXEL_EDIT;
constexpr u32 kMaxNames = 64;

bool copy_names(const VfStr* names, u32 count, const char* what, std::string_view system,
                std::vector<std::string>* out, std::string* error) {
    if (count > kMaxNames || (count > 0 && !names)) {
        *error = "system '" + std::string(system) + "': " + what + " must hold 0.." +
                 std::to_string(kMaxNames) + " names";
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        out->emplace_back(to_view(names[i]));
    }
    return true;
}

} // namespace

VfResult SystemRegistry::add(const VfSystemDesc& desc, u32 owner, ecs::World& world,
                             const ResourceRegistry& resources, VfSystemId* out_id, std::string* error) {
    const std::string_view name = to_view(desc.name);
    const std::string prefix = "system '" + std::string(name) + "': ";
    if (!valid_name(name)) {
        *error = "system name '" + std::string(name) + "' must look like 'namespace:snake_name'";
        return VF_ERR_INVALID_ARG;
    }
    if (!desc.fn) {
        *error = prefix + "fn is NULL";
        return VF_ERR_INVALID_ARG;
    }
    if (desc.phase < VF_PHASE_BEGIN_TICK || desc.phase > VF_PHASE_END_TICK) {
        *error = prefix + "unknown phase " + std::to_string(desc.phase);
        return VF_ERR_INVALID_ARG;
    }
    if (desc.flags & ~kKnownFlags) {
        *error = prefix + "unknown flags " + std::to_string(desc.flags & ~kKnownFlags);
        return VF_ERR_INVALID_ARG;
    }
    if (desc.mode.len != 0) {
        *error = prefix + "per-mode systems are not implemented yet (roadmap phase 7)";
        return VF_ERR_NOT_IMPLEMENTED;
    }
    if ((desc.term_count > 0 && !desc.terms) || (desc.resource_count > 0 && !desc.resources)) {
        *error = prefix + "terms/resources pointer is NULL";
        return VF_ERR_INVALID_ARG;
    }
    for (const SystemEntry& s : m_systems) {
        if (s.name == name) {
            *error = "system '" + std::string(name) + "' is already registered";
            return VF_ERR_ALREADY_EXISTS;
        }
    }

    SystemEntry e;
    e.name = std::string(name);
    e.name_hash = fnv1a(name);
    e.phase = desc.phase;
    e.every_n_ticks = desc.every_n_ticks == 0 ? 1 : desc.every_n_ticks;
    e.flags = desc.flags;
    e.grain = desc.grain;
    e.fn = desc.fn;
    e.user = desc.user;
    e.owner = owner;

    for (u32 i = 0; i < desc.resource_count; ++i) {
        const VfResourceAccess& ra = desc.resources[i];
        const ResourceEntry* r = resources.get(ra.resource);
        if (!r) {
            *error = prefix + "unknown resource id " + std::to_string(ra.resource) +
                     " (register resources before the systems that use them)";
            return VF_ERR_INVALID_HANDLE;
        }
        if (ra.access != VF_ACCESS_READ && ra.access != VF_ACCESS_WRITE) {
            *error = prefix + "resource '" + r->type.name + "' access must be READ or WRITE";
            return VF_ERR_INVALID_ARG;
        }
        if (ra.access == VF_ACCESS_WRITE && r->type.name.starts_with("core:")) {
            *error = prefix + "resource '" + r->type.name + "' is owned by the engine and read-only";
            return VF_ERR_INVALID_ARG;
        }
        e.resources.push_back(ra);
    }
    if (!copy_names(desc.run_after, desc.run_after_count, "run_after", name, &e.run_after, error) ||
        !copy_names(desc.run_before, desc.run_before_count, "run_before", name, &e.run_before, error)) {
        return VF_ERR_INVALID_ARG;
    }

    if (desc.term_count > 0) {
        bool any_column = false;
        for (u32 i = 0; i < desc.term_count; ++i) {
            e.terms.push_back(ecs::QueryTerm{desc.terms[i].component, desc.terms[i].access});
            any_column |= column_access(desc.terms[i].access);
        }
        if (!any_column) {
            *error = prefix + "a query needs at least one READ/WRITE term (filters alone match no data)";
            return VF_ERR_INVALID_ARG;
        }
        std::string qerror;
        e.query = world.query_create(e.terms.data(), static_cast<u32>(e.terms.size()), &qerror);
        if (e.query == 0) {
            *error = prefix + qerror;
            return VF_ERR_INVALID_ARG;
        }
    }

    e.id = m_next_id++;
    if (out_id) {
        *out_id = e.id;
    }
    m_systems.push_back(std::move(e));
    m_dirty = true;
    return VF_OK;
}

void SystemRegistry::remove_owner(u32 owner, ecs::World& world) {
    for (const SystemEntry& s : m_systems) {
        if (s.owner == owner) {
            world.query_destroy(s.query);
        }
    }
    std::erase_if(m_systems, [owner](const SystemEntry& s) { return s.owner == owner; });
    m_dirty = true;
}

const std::vector<u32>& SystemRegistry::schedule(VfPhaseId phase) {
    if (m_dirty) {
        rebuild_schedule();
    }
    return m_schedule[phase];
}

void SystemRegistry::rebuild_schedule() {
    // Per phase: Kahn's algorithm; among ready systems the earliest registered goes first, so the
    // order is deterministic and equals registration order when nothing is declared.
    m_dirty = false;
    for (VfPhaseId phase = VF_PHASE_BEGIN_TICK; phase <= VF_PHASE_END_TICK; ++phase) {
        std::vector<u32>& out = m_schedule[phase];
        out.clear();
        std::vector<u32> nodes;
        for (u32 i = 0; i < m_systems.size(); ++i) {
            if (m_systems[i].phase == phase) {
                nodes.push_back(i);
            }
        }
        auto local = [&](std::string_view name) -> i32 {
            for (u32 k = 0; k < nodes.size(); ++k) {
                if (m_systems[nodes[k]].name == name) {
                    return static_cast<i32>(k);
                }
            }
            return -1;
        };
        std::vector<std::vector<u32>> next(nodes.size());
        std::vector<u32> indegree(nodes.size(), 0);
        auto edge = [&](u32 from, u32 to) {
            next[from].push_back(to);
            ++indegree[to];
        };
        for (u32 k = 0; k < nodes.size(); ++k) {
            const SystemEntry& s = m_systems[nodes[k]];
            for (const std::string& a : s.run_after) {
                if (const i32 j = local(a); j >= 0) {
                    edge(static_cast<u32>(j), k);
                } else {
                    VF_WARN("systems",
                            "system '{}': run_after '{}' is not a system of the same phase (ignored)", s.name,
                            a);
                }
            }
            for (const std::string& b : s.run_before) {
                if (const i32 j = local(b); j >= 0) {
                    edge(k, static_cast<u32>(j));
                } else {
                    VF_WARN("systems",
                            "system '{}': run_before '{}' is not a system of the same phase (ignored)",
                            s.name, b);
                }
            }
        }
        std::vector<bool> done(nodes.size(), false);
        for (usize placed = 0; placed < nodes.size();) {
            i32 pick = -1;
            for (u32 k = 0; k < nodes.size(); ++k) {
                if (!done[k] && indegree[k] == 0) {
                    pick = static_cast<i32>(k);
                    break;
                }
            }
            if (pick < 0) {
                // A cycle: keep the rest in registration order and say so.
                for (u32 k = 0; k < nodes.size(); ++k) {
                    if (!done[k]) {
                        VF_ERROR("systems",
                                 "system '{}' is in an ordering cycle (run_after/run_before); "
                                 "running it in registration order",
                                 m_systems[nodes[k]].name);
                        done[k] = true;
                        out.push_back(nodes[k]);
                        ++placed;
                    }
                }
                break;
            }
            done[static_cast<u32>(pick)] = true;
            out.push_back(nodes[static_cast<u32>(pick)]);
            ++placed;
            for (u32 to : next[static_cast<u32>(pick)]) {
                --indegree[to];
            }
        }
    }
}

void SystemRegistry::call(VfEngine& engine, SystemEntry& s, u64 tick, float dt) {
    VfSystemCtx ctx;
    ctx.engine = &engine;
    ctx.rng_key = s.name_hash;
    ctx.tick = tick;
    ctx.cmds = &engine.phase_buffer;
    ctx.system = &s;

    VfIter it{};
    it.tick = tick;
    it.dt = dt;

    auto report = [&](VfResult r) {
        if (r == VF_ERR_GAME_PANIC) {
            s.enabled = false;
            VF_ERROR("systems", "system '{}' panicked and is disabled until the game is reloaded", s.name);
        } else if (r != VF_OK) {
            VF_WARN("systems", "system '{}' returned error {}", s.name, r);
        }
    };

    if (s.query == 0) {
        if (tick % s.every_n_ticks == 0) {
            report(s.fn(&ctx, &it, s.user));
        }
        return;
    }

    // Column element sizes (component layouts may change across a hot reload).
    u32 sizes[32] = {};
    u32 columns = 0;
    for (const ecs::QueryTerm& t : s.terms) {
        if (column_access(t.access)) {
            sizes[columns++] = engine.world.component(t.component)->type.size;
        }
    }
    it.column_count = columns;
    const u64 every = s.every_n_ticks;
    const u64 slice = tick % every;
    void* shifted[32] = {};

    engine.world.query_each(s.query, [&](const VfEntity* entities, u32 count, void* const* cols) {
        if (!s.enabled) {
            return; // panicked on an earlier table of this tick
        }
        // every = N: each tick handles 1/N of every table's rows, so each entity is visited once
        // per N ticks and the load stays flat (docs/architecture/03, "Размазывание нагрузки").
        const u64 begin = count * slice / every;
        const u64 end = count * (slice + 1) / every;
        if (begin == end) {
            return;
        }
        for (u32 i = 0; i < columns; ++i) {
            shifted[i] = cols[i] ? static_cast<u8*>(cols[i]) + begin * sizes[i] : nullptr;
        }
        it.count = static_cast<u32>(end - begin);
        it.entities = entities + begin;
        it.columns = shifted;
        report(s.fn(&ctx, &it, s.user));
    });
}

void SystemRegistry::run_phase(VfEngine& engine, VfPhaseId phase, u64 tick, float dt) {
    for (u32 index : schedule(phase)) {
        SystemEntry& s = m_systems[index];
        if (!s.enabled) {
            continue;
        }
        ZoneScopedN("system");
        ZoneName(s.name.data(), s.name.size());
        call(engine, s, tick, dt);
    }
}

} // namespace vf
