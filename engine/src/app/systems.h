#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "ecs/command_buffer.h"
#include "ecs/world.h"
#include "world/edits.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

struct VfEngine;

namespace vf {

class ResourceRegistry;

enum : u32 { kOwnerEngine = 0, kOwnerGame = 1 };

// Rows per system task when the system does not set `grain`. Fixed (never derived from the thread
// count): task boundaries decide RNG streams and buffer order, so they must not depend on threads.
constexpr u32 kDefaultGrain = 1024;

struct PendingCommand {
    std::string name;
    std::string args_json;
};

// What a system touches, for the conflict graph (docs/architecture/07, "Граф систем").
struct SystemAccess {
    enum Kind : u8 { Component, Resource };
    Kind kind;
    u32 id;
    bool write;
};

struct SystemEntry {
    VfSystemId id = 0;
    std::string name;
    u64 name_hash = 0;
    VfPhaseId phase = VF_PHASE_TICK;
    u32 every_n_ticks = 1;
    u32 flags = 0; // VF_SYSTEM_FLAG_*
    u32 grain = 0;
    std::vector<ecs::QueryTerm> terms;       // as declared (columns, filters, lookups)
    ecs::QueryId query = 0;                  // 0: no query, called once per matching tick
    std::vector<VfResourceAccess> resources; // declared resource access
    std::vector<SystemAccess> access;        // components and resources, read or write
    std::vector<std::string> run_after;      // names of systems of the same phase
    std::vector<std::string> run_before;
    std::string mode; // runs only while this mode is in the stack; empty: always
    VfSystemFn fn = nullptr;
    void* user = nullptr;
    u32 owner = kOwnerEngine;
    u32 wave = 0; // systems of one wave of a phase run in parallel
    bool enabled = true;
    // A subscription to voxel changes: called with batches of changes instead of `fn`.
    VfVoxelChangeFn voxel_fn = nullptr;
    u64 voxel_channels = 0; // bit mask of channel ids
    // Events (EventRegistry generations): the system reads events merged after `events_after`;
    // `events_seen` is the generation at the start of its latest run.
    u64 events_after = 0;
    u64 events_seen = 0;

    bool main_thread() const {
        return (flags & (VF_SYSTEM_FLAG_MAIN_THREAD | VF_SYSTEM_FLAG_EXCLUSIVE)) != 0;
    }
    // May this system read component `c` (components_get)? Columns and VF_ACCESS_LOOKUP count.
    bool can_read(VfComponentId c) const;
};

} // namespace vf

// Opaque context handed to systems (declared in vf_api.h).
struct VfSystemCtx {
    VfEngine* engine = nullptr;
    vf::u64 rng_key = 0; // system name hash (+ task ordinal): separates RNG streams per caller
    vf::u64 tick = 0;
    vf::u64 rng_counter = 0;
    vf::ecs::CommandBuffer* cmds = nullptr;       // structural changes of this invocation
    const vf::SystemEntry* system = nullptr;      // NULL in commands (full access)
    vf::world::EditBuffer* voxel_edits = nullptr; // NULL in commands: edits apply at once
};

// Opaque context handed to commands and queries. `sys` lets commands use the system-context API
// (resources, rng) via VfEngineApi::cmd_ctx_as_system.
struct VfCmdCtx {
    VfEngine* engine = nullptr;
    VfSystemCtx sys;
};

namespace vf {

// One call of a system: a whole system without a query, or up to `grain` rows of one table.
// Everything a task produces stays in the task until the sync point, where tasks are merged in
// task order (wave, schedule order, table, row range) — never in thread completion order.
struct SystemTask {
    struct LogRecord {
        u32 level;
        std::string module, file, msg;
        u32 line;
    };
    u32 system = 0; // index into SystemRegistry::all()
    VfSystemCtx ctx;
    VfIter it{};
    void* columns[32] = {};
    ecs::CommandBuffer cmds;
    world::EditBuffer voxel_edits;
    std::vector<PendingCommand> submitted; // command_submit from the task
    std::vector<LogRecord> logs;           // game log lines from the task
    struct EventRecord {
        VfEventId id;
        u32 n;
        usize offset; // into event_data
    };
    std::vector<EventRecord> events; // events_send from the task, merged at the sync point
    std::vector<u8> event_data;
    VfResult result = VF_OK;
};

// The task running on this thread, or NULL outside system calls. The API layer routes
// command_submit and game logging through it so that their order is deterministic.
SystemTask* current_task();

// System registry and scheduler (docs/architecture/03-ecs-and-simulation.md, 07-threading-memory.md).
// A system with component terms is called once per table chunk of up to `grain` rows (a row slice
// of each table with every_n_ticks > 1), never once per entity. Within a phase the schedule is
// deterministic (run_after/run_before, otherwise registration order); systems that do not
// conflict on data share a wave, and the tasks of a wave run in parallel on the job pool.
class SystemRegistry {
  public:
    VfResult add(const VfSystemDesc& desc, u32 owner, ecs::World& world, const ResourceRegistry& resources,
                 VfSystemId* out_id, std::string* error);
    // A subscription is an exclusive main-thread system that runs when there are changes.
    VfResult add_voxel_subscription(const VfVoxelSubscriptionDesc& desc, u32 owner,
                                    const world::ChannelRegistry& channels, std::string* error);
    // Bit mask of the channels that the subscribers of a phase watch.
    u64 voxel_channels(VfPhaseId phase) const;
    void remove_owner(u32 owner, ecs::World& world);
    // Runs the systems of `phase` and then its sync point (buffers, submitted commands, logs).
    void run_phase(VfEngine& engine, VfPhaseId phase, u64 tick, float dt);
    usize count() const { return m_systems.size(); }
    const std::vector<SystemEntry>& all() const { return m_systems; }
    // Systems of `phase` in execution order, sorted by wave (indices into all()).
    const std::vector<u32>& schedule(VfPhaseId phase);

  private:
    void rebuild_schedule();
    void gather(VfEngine& engine, const SystemEntry& s, u32 index, u64 tick, float dt);
    SystemTask& next_task(VfEngine& engine);
    void run_wave(VfEngine& engine, usize first_task);
    static void run_task_range(u32 begin, u32 end, void* user);
    void run_task(SystemTask& task);
    void sync_voxels(VfEngine& engine, VfPhaseId phase);

    std::vector<const world::EditBuffer*> m_edit_buffers;
    std::vector<SystemEntry> m_systems; // registration order
    std::vector<u32> m_schedule[VF_PHASE_END_TICK + 1];
    bool m_dirty = true;
    VfSystemId m_next_id = 1;

    // Per-phase task storage, reused every tick (no allocations in steady state).
    std::vector<std::unique_ptr<SystemTask>> m_tasks;
    usize m_task_count = 0;
    usize m_wave_begin = 0;                        // first task of the wave being run
    std::unique_ptr<std::atomic<u8>[]> m_panicked; // per system, set by tasks on any thread
    usize m_panicked_size = 0;
    std::vector<std::pair<std::string, u64>> m_saved_events; // event cursors across a reload
};

} // namespace vf
