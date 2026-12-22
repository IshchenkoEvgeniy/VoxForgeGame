#include "app/systems.h"

#include "app/engine.h"
#include "app/resources.h"
#include "core/log.h"
#include "core/profiler.h"

#include <algorithm>
#include <cstddef>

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

u64 mix64(u64 x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Two systems conflict when one writes data (a component or resource) the other reads or
// writes, or when either is exclusive. Conflicting systems never share a wave.
bool conflicts(const SystemEntry& a, const SystemEntry& b) {
    if ((a.flags | b.flags) & VF_SYSTEM_FLAG_EXCLUSIVE) {
        return true;
    }
    for (const SystemAccess& x : a.access) {
        for (const SystemAccess& y : b.access) {
            if (x.kind == y.kind && x.id == y.id && (x.write || y.write)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

bool SystemEntry::can_read(VfComponentId c) const {
    for (const SystemAccess& a : access) {
        if (a.kind == SystemAccess::Component && a.id == c) {
            return true;
        }
    }
    return false;
}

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

    for (const VfResourceAccess& ra : e.resources) {
        e.access.push_back(SystemAccess{SystemAccess::Resource, ra.resource, ra.access == VF_ACCESS_WRITE});
    }
    // Columns and filters go to the query; VF_ACCESS_LOOKUP only declares components_get access.
    std::vector<ecs::QueryTerm> query_terms;
    bool any_column = false;
    for (u32 i = 0; i < desc.term_count; ++i) {
        const VfTermDesc& t = desc.terms[i];
        e.terms.push_back(ecs::QueryTerm{t.component, t.access});
        if (t.access == VF_ACCESS_LOOKUP) {
            const ecs::ComponentEntry* c = world.component(t.component);
            if (!c || c->tag) {
                *error =
                    prefix + "lookup term " + std::to_string(i) +
                    (c ? ": '" + c->type.name + "' is a tag (no data to read)" : ": unknown component id");
                return VF_ERR_INVALID_ARG;
            }
            e.access.push_back(SystemAccess{SystemAccess::Component, t.component, false});
            continue;
        }
        query_terms.push_back(e.terms.back());
        if (column_access(t.access)) {
            any_column = true;
            const bool write = t.access == VF_ACCESS_WRITE || t.access == VF_ACCESS_OPTIONAL_WRITE;
            e.access.push_back(SystemAccess{SystemAccess::Component, t.component, write});
        }
    }
    if (!query_terms.empty()) {
        if (!any_column) {
            *error = prefix + "a query needs at least one READ/WRITE term (filters alone match no data)";
            return VF_ERR_INVALID_ARG;
        }
        std::string qerror;
        e.query = world.query_create(query_terms.data(), static_cast<u32>(query_terms.size()), &qerror);
        if (e.query == 0) {
            *error = prefix + qerror;
            return VF_ERR_INVALID_ARG;
        }
    }

    for (const auto& [saved_name, seen] : m_saved_events) {
        if (saved_name == e.name) {
            e.events_seen = e.events_after = seen;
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

VfResult SystemRegistry::add_voxel_subscription(const VfVoxelSubscriptionDesc& desc, u32 owner,
                                                const world::ChannelRegistry& channels, std::string* error) {
    const std::string_view name = to_view(desc.name);
    const std::string prefix = "voxel subscription '" + std::string(name) + "': ";
    if (!valid_name(name)) {
        *error = prefix + "the name must look like 'namespace:snake_name'";
        return VF_ERR_INVALID_ARG;
    }
    const VfPhaseId phase = desc.phase == 0 ? VF_PHASE_POST_TICK : desc.phase;
    if (!desc.fn || phase > VF_PHASE_END_TICK || (desc.channel_count > 0 && !desc.channels)) {
        *error = prefix + "fn or channels is NULL, or the phase is unknown";
        return VF_ERR_INVALID_ARG;
    }
    SystemEntry e;
    for (u32 i = 0; i < desc.channel_count; ++i) {
        if (desc.channels[i] >= channels.count()) {
            *error = prefix + "unknown channel id " + std::to_string(desc.channels[i]) +
                     " (register channels before subscribing to them)";
            return VF_ERR_INVALID_HANDLE;
        }
        e.voxel_channels |= u64{1} << desc.channels[i];
    }
    if (desc.channel_count == 0) {
        e.voxel_channels = ~u64{0};
    }
    for (const SystemEntry& s : m_systems) {
        if (s.name == name) {
            *error = prefix + "a system or subscription with this name is already registered";
            return VF_ERR_ALREADY_EXISTS;
        }
    }
    e.id = m_next_id++;
    e.name = std::string(name);
    e.name_hash = fnv1a(name);
    e.phase = phase;
    e.flags = VF_SYSTEM_FLAG_EXCLUSIVE | VF_SYSTEM_FLAG_MAIN_THREAD | VF_SYSTEM_FLAG_VOXEL_EDIT;
    e.voxel_fn = desc.fn;
    e.user = desc.user;
    e.owner = owner;
    m_systems.push_back(std::move(e));
    m_dirty = true;
    return VF_OK;
}

u64 SystemRegistry::voxel_channels(VfPhaseId phase) const {
    u64 mask = 0;
    for (const SystemEntry& s : m_systems) {
        mask |= s.phase == phase && s.enabled ? s.voxel_channels : 0;
    }
    return mask;
}

void SystemRegistry::remove_owner(u32 owner, ecs::World& world) {
    m_saved_events.clear();
    for (const SystemEntry& s : m_systems) {
        if (s.owner == owner) {
            world.query_destroy(s.query);
            // A reloaded system continues where it stopped: it must not read events twice.
            m_saved_events.emplace_back(s.name, s.events_seen);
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

        // Waves: a system goes after every earlier system it conflicts with or is ordered after.
        // Systems of one wave touch disjoint data, so running them in parallel gives the same
        // result as running them in schedule order.
        std::vector<u32> pos(nodes.size());
        for (u32 k = 0; k < out.size(); ++k) {
            for (u32 n = 0; n < nodes.size(); ++n) {
                if (nodes[n] == out[k]) {
                    pos[n] = k;
                }
            }
        }
        std::vector<std::vector<bool>> ordered(nodes.size(), std::vector<bool>(nodes.size(), false));
        for (u32 from = 0; from < nodes.size(); ++from) {
            for (u32 to : next[from]) {
                ordered[from][to] = true;
            }
        }
        for (u32 k = 0; k < out.size(); ++k) {
            SystemEntry& s = m_systems[out[k]];
            s.wave = 0;
            for (u32 j = 0; j < k; ++j) {
                const SystemEntry& prev = m_systems[out[j]];
                u32 a = 0, b = 0;
                for (u32 n = 0; n < nodes.size(); ++n) {
                    if (pos[n] == j) {
                        a = n;
                    }
                    if (pos[n] == k) {
                        b = n;
                    }
                }
                if (ordered[a][b] || conflicts(prev, s)) {
                    s.wave = std::max(s.wave, prev.wave + 1);
                }
            }
        }
        std::stable_sort(out.begin(), out.end(),
                         [&](u32 x, u32 y) { return m_systems[x].wave < m_systems[y].wave; });
    }
    if (m_panicked_size < m_systems.size()) {
        m_panicked_size = m_systems.size();
        m_panicked = std::make_unique<std::atomic<u8>[]>(m_panicked_size);
    }
}

namespace {
thread_local SystemTask* t_current_task = nullptr;
} // namespace

SystemTask* current_task() {
    return t_current_task;
}

SystemTask& SystemRegistry::next_task(VfEngine& engine) {
    if (m_task_count == m_tasks.size()) {
        m_tasks.push_back(std::make_unique<SystemTask>());
    }
    SystemTask& t = *m_tasks[m_task_count];
    // Slot 0 is the commands' buffer; every task of a phase has its own provisional-id slot.
    t.cmds.reset(&engine.world, static_cast<u32>(m_task_count) + 1, false);
    t.submitted.clear();
    t.logs.clear();
    t.voxel_edits.clear();
    t.result = VF_OK;
    ++m_task_count;
    return t;
}

void SystemRegistry::gather(VfEngine& engine, const SystemEntry& s, u32 index, u64 tick, float dt) {
    auto make = [&](u64 ordinal) -> SystemTask& {
        SystemTask& t = next_task(engine);
        t.system = index;
        t.ctx = VfSystemCtx{};
        t.ctx.engine = &engine;
        // Task 0 keeps the plain system stream; others mix in their ordinal (thread-independent).
        t.ctx.rng_key = ordinal == 0 ? s.name_hash : mix64(s.name_hash ^ mix64(ordinal));
        t.ctx.tick = tick;
        t.ctx.cmds = &t.cmds;
        t.ctx.system = &s;
        t.ctx.voxel_edits = &t.voxel_edits;
        t.it = VfIter{};
        t.it.tick = tick;
        t.it.dt = dt;
        return t;
    };
    if (s.voxel_fn) {
        if (!engine.voxels.logs[s.phase].empty()) {
            make(0);
        }
        return;
    }
    if (s.query == 0) {
        if (tick % s.every_n_ticks == 0) {
            make(0);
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
    const u64 every = s.every_n_ticks;
    const u64 slice = tick % every;
    const u32 grain = s.grain != 0 ? s.grain : kDefaultGrain;
    u64 ordinal = 0;
    engine.world.query_each(s.query, [&](const VfEntity* entities, u32 count, void* const* cols) {
        // every = N: each tick handles 1/N of every table's rows, so each entity is visited once
        // per N ticks and the load stays flat (docs/architecture/03, "Размазывание нагрузки").
        const u32 begin = static_cast<u32>(count * slice / every);
        const u32 end = static_cast<u32>(count * (slice + 1) / every);
        for (u32 row = begin; row < end; row += grain) {
            const u32 n = std::min(grain, end - row);
            SystemTask& t = make(ordinal++);
            for (u32 i = 0; i < columns; ++i) {
                t.columns[i] = cols[i] ? static_cast<u8*>(cols[i]) + usize(row) * sizes[i] : nullptr;
            }
            t.it.count = n;
            t.it.column_count = columns;
            t.it.entities = entities + row;
            t.it.columns = t.columns;
        }
    });
}

void SystemRegistry::run_task(SystemTask& task) {
    if (m_panicked[task.system].load(std::memory_order_relaxed)) {
        return; // the system panicked in another task of this wave
    }
    const SystemEntry& s = m_systems[task.system];
    ZoneScopedN("system");
    ZoneName(s.name.data(), s.name.size());
    t_current_task = &task;
    if (s.voxel_fn) {
        static_assert(sizeof(world::VoxelChange) == sizeof(VfVoxelChange) &&
                      offsetof(world::VoxelChange, new_value) == offsetof(VfVoxelChange, new_value));
        const VoxelRuntime& v = task.ctx.engine->voxels;
        v.logs[s.phase].deliver(v.world, s.voxel_channels, [&](const world::VoxelChange* c, u32 n) {
            const auto* changes = reinterpret_cast<const VfVoxelChange*>(c);
            task.result = s.voxel_fn(&task.ctx, changes, n, s.user);
            return task.result == VF_OK;
        });
    } else {
        task.result = s.fn(&task.ctx, &task.it, s.user);
    }
    t_current_task = nullptr;
    if (task.result == VF_ERR_GAME_PANIC) {
        m_panicked[task.system].store(1, std::memory_order_relaxed);
    }
}

void SystemRegistry::run_task_range(u32 begin, u32 end, void* user) {
    auto* self = static_cast<SystemRegistry*>(user);
    for (u32 i = begin; i < end; ++i) {
        SystemTask& t = *self->m_tasks[self->m_wave_begin + i];
        if (!self->m_systems[t.system].main_thread()) {
            self->run_task(t);
        }
    }
}

void SystemRegistry::run_wave(VfEngine& engine, usize first_task) {
    m_wave_begin = first_task;
    const u32 n = static_cast<u32>(m_task_count - first_task);
    engine.jobs.parallel_for(n, 1, &SystemRegistry::run_task_range, this);
    for (usize i = first_task; i < m_task_count; ++i) { // main-thread and exclusive systems
        SystemTask& t = *m_tasks[i];
        if (m_systems[t.system].main_thread()) {
            run_task(t);
        }
    }
    // Results in task order on the main thread: logging and disabling are deterministic.
    for (usize i = first_task; i < m_task_count; ++i) {
        SystemTask& t = *m_tasks[i];
        SystemEntry& s = m_systems[t.system];
        for (const SystemTask::LogRecord& r : t.logs) {
            log::write(static_cast<log::Level>(r.level), r.module, r.file, r.line, r.msg);
        }
        t.logs.clear();
        if (t.result == VF_ERR_GAME_PANIC && s.enabled) {
            s.enabled = false;
            VF_ERROR("systems", "system '{}' panicked and is disabled until the game is reloaded", s.name);
        } else if (t.result != VF_OK && t.result != VF_ERR_GAME_PANIC) {
            VF_WARN("systems", "system '{}' returned error {}", s.name, t.result);
        }
    }
}

void SystemRegistry::run_phase(VfEngine& engine, VfPhaseId phase, u64 tick, float dt) {
    const std::vector<u32>& order = schedule(phase);
    m_task_count = 0;
    for (usize i = 0; i < m_panicked_size; ++i) {
        m_panicked[i].store(0, std::memory_order_relaxed);
    }
    for (usize k = 0; k < order.size();) {
        const u32 wave = m_systems[order[k]].wave;
        const usize first_task = m_task_count;
        {
            ZoneScopedN("gather");
            for (; k < order.size() && m_systems[order[k]].wave == wave; ++k) {
                SystemEntry& s = m_systems[order[k]];
                if (!s.enabled) {
                    continue;
                }
                if (s.query != 0 || tick % s.every_n_ticks == 0) {
                    // This run reads the events merged since the previous one.
                    s.events_after = s.events_seen;
                    s.events_seen = engine.events.generation();
                }
                gather(engine, s, order[k], tick, dt);
            }
        }
        run_wave(engine, first_task);
    }

    // Sync point: structural changes of the phase, then its events and the commands submitted by
    // it, in task order.
    ZoneScopedN("sync");
    engine.events.begin_merge(tick);
    for (usize i = 0; i < m_task_count; ++i) {
        SystemTask& t = *m_tasks[i];
        t.cmds.flush();
        for (const SystemTask::EventRecord& r : t.events) {
            EventChannel* c = engine.events.get(r.id);
            if (!c) {
                continue;
            }
            u8* data = t.event_data.data() + r.offset;
            t.cmds.resolve_entity_fields(c->type, data, r.n); // provisional ids -> real ids
            engine.events.append(*c, data, r.n);
        }
        t.events.clear();
        t.event_data.clear();
        for (PendingCommand& c : t.submitted) {
            if (engine.pending_commands.size() >= kMaxPendingCommands) {
                VF_WARN("systems", "pending command queue is full ({}): '{}' from system '{}' dropped",
                        kMaxPendingCommands, c.name, m_systems[t.system].name);
                continue;
            }
            engine.pending_commands.push_back(std::move(c));
        }
        t.submitted.clear();
    }
    engine.events.end_merge();
    sync_voxels(engine, phase);
    m_task_count = 0;
}

void SystemRegistry::sync_voxels(VfEngine& engine, VfPhaseId phase) {
    engine.voxels.logs[phase].clear(); // delivered; edits of this phase are seen in the next tick
    m_edit_buffers.clear();
    for (usize i = 0; i < m_task_count; ++i) {
        if (!m_tasks[i]->voxel_edits.empty()) {
            m_edit_buffers.push_back(&m_tasks[i]->voxel_edits);
        }
    }
    if (m_edit_buffers.empty()) {
        return;
    }
    const world::EditStats stats = apply_voxel_edits(engine, m_edit_buffers);
    if (stats.not_loaded > 0 && engine.tick >= engine.voxels.next_warning_tick) {
        engine.voxels.next_warning_tick = engine.tick + 300; // not every tick: it would flood the log
        VF_WARN("systems", "{} voxel edits outside the loaded chunks were dropped (see world.stats)",
                stats.not_loaded);
    }
}

} // namespace vf
