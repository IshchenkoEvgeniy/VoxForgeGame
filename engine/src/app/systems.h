#pragma once

#include "vf/vf_api.h"

#include "core/types.h"

#include <string>
#include <vector>

struct VfEngine;

namespace vf {

enum : u32 { kOwnerEngine = 0, kOwnerGame = 1 };

struct SystemEntry {
    VfSystemId id = 0;
    std::string name;
    u64 name_hash = 0;
    VfPhaseId phase = VF_PHASE_TICK;
    u32 every_n_ticks = 1;
    VfSystemFn fn = nullptr;
    void* user = nullptr;
    u32 owner = kOwnerEngine;
    bool enabled = true;
};

// Phase 0 registry: systems without component terms, run on the main thread once per matching tick.
// Component queries, the R/W dependency graph and parallel execution arrive in roadmap phase 2.
class SystemRegistry {
  public:
    VfResult add(const VfSystemDesc& desc, u32 owner, VfSystemId* out_id, std::string* error);
    void remove_owner(u32 owner);
    void run_phase(VfEngine& engine, VfPhaseId phase, u64 tick, float dt);
    usize count() const { return m_systems.size(); }
    const std::vector<SystemEntry>& all() const { return m_systems; }

  private:
    std::vector<SystemEntry> m_systems;
    VfSystemId m_next_id = 1;
};

} // namespace vf

// Opaque context handed to systems (declared in vf_api.h).
struct VfSystemCtx {
    VfEngine* engine = nullptr;
    vf::u64 rng_key = 0; // hash of the system/command name: separates RNG streams per caller
    vf::u64 tick = 0;
    vf::u64 rng_counter = 0;
};

// Opaque context handed to commands and queries. `sys` lets commands use the system-context API
// (resources, rng) via VfEngineApi::cmd_ctx_as_system.
struct VfCmdCtx {
    VfEngine* engine = nullptr;
    VfSystemCtx sys;
};
