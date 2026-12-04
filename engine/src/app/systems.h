#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "ecs/world.h"

#include <string>
#include <vector>

struct VfEngine;

namespace vf::ecs {
class CommandBuffer;
}

namespace vf {

class ResourceRegistry;

enum : u32 { kOwnerEngine = 0, kOwnerGame = 1 };

struct SystemEntry {
    VfSystemId id = 0;
    std::string name;
    u64 name_hash = 0;
    VfPhaseId phase = VF_PHASE_TICK;
    u32 every_n_ticks = 1;
    u32 flags = 0; // VF_SYSTEM_FLAG_*
    u32 grain = 0;
    std::vector<ecs::QueryTerm> terms;       // as declared (columns and filters)
    ecs::QueryId query = 0;                  // 0: no terms, called once per matching tick
    std::vector<VfResourceAccess> resources; // declared resource access
    std::vector<std::string> run_after;      // names of systems of the same phase
    std::vector<std::string> run_before;
    VfSystemFn fn = nullptr;
    void* user = nullptr;
    u32 owner = kOwnerEngine;
    bool enabled = true;
};

// System registry and scheduler (docs/architecture/03-ecs-and-simulation.md, 07-threading-memory.md).
// A system with component terms is called once per matching table (or a row slice of it with
// every_n_ticks > 1), never once per entity. Within a phase systems run in a deterministic order:
// explicit run_after/run_before, otherwise registration order.
class SystemRegistry {
  public:
    VfResult add(const VfSystemDesc& desc, u32 owner, ecs::World& world, const ResourceRegistry& resources,
                 VfSystemId* out_id, std::string* error);
    void remove_owner(u32 owner, ecs::World& world);
    void run_phase(VfEngine& engine, VfPhaseId phase, u64 tick, float dt);
    usize count() const { return m_systems.size(); }
    const std::vector<SystemEntry>& all() const { return m_systems; }
    // Systems of `phase` in execution order (indices into all()).
    const std::vector<u32>& schedule(VfPhaseId phase);

  private:
    void rebuild_schedule();
    void call(VfEngine& engine, SystemEntry& s, u64 tick, float dt);

    std::vector<SystemEntry> m_systems; // registration order
    std::vector<u32> m_schedule[VF_PHASE_END_TICK + 1];
    bool m_dirty = true;
    VfSystemId m_next_id = 1;
};

} // namespace vf

// Opaque context handed to systems (declared in vf_api.h).
struct VfSystemCtx {
    VfEngine* engine = nullptr;
    vf::u64 rng_key = 0; // hash of the system/command name: separates RNG streams per caller
    vf::u64 tick = 0;
    vf::u64 rng_counter = 0;
    vf::ecs::CommandBuffer* cmds = nullptr;  // structural changes of this invocation
    const vf::SystemEntry* system = nullptr; // NULL in commands (full access)
};

// Opaque context handed to commands and queries. `sys` lets commands use the system-context API
// (resources, rng) via VfEngineApi::cmd_ctx_as_system.
struct VfCmdCtx {
    VfEngine* engine = nullptr;
    VfSystemCtx sys;
};
