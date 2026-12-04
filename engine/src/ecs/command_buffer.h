#pragma once

#include "vf/vf_api.h"

#include "core/types.h"

#include <string>
#include <vector>

namespace vf::reflect {
struct TypeInfo;
}

namespace vf::ecs {

class World;
struct ComponentEntry;

// Provisional entity handle returned by spawn inside systems: bit 63 | buffer slot << 32 | index.
// Real ids never have bit 63 set (it is a flecs id flag). The handle is valid in later calls of
// the same buffer and inside VF_FIELD_ENTITY fields of data recorded in it; flush replaces it
// with the real id. docs/architecture/03-ecs-and-simulation.md, "Командные буферы".
constexpr u64 kProvisionalBit = 1ull << 63;
inline bool is_provisional(VfEntity e) {
    return (e & kProvisionalBit) != 0;
}

// Structural changes recorded by one system task (or one command) and applied at a sync point.
// Not thread-safe: every task owns its buffer. Ops are applied in recording order; buffers are
// flushed in a deterministic order (phase, system, task), never in thread completion order.
class CommandBuffer {
  public:
    // immediate_ids: spawn creates real (empty) entities right away. Only for code that runs on
    // the main thread with exclusive world access (commands between ticks).
    void reset(World* world, u32 slot, bool immediate_ids);

    // Validation happens in the API layer; these only record.
    void spawn(const ComponentEntry* const* comps, u32 comp_count, const void* const* data, u32 n,
               VfEntity* out);
    void destroy(const VfEntity* entities, u32 n);
    void set(const ComponentEntry& c, const VfEntity* entities, const void* data, u32 n);
    void remove(const ComponentEntry& c, const VfEntity* entities, u32 n);

    // True if `e` is a provisional handle issued by this buffer.
    bool owns(VfEntity e) const;
    bool empty() const { return m_ops.empty(); }

    // Applies all ops in order and clears the buffer. Ops on entities that died earlier in the
    // flush are skipped (counted in skipped()).
    void flush();
    u64 skipped() const { return m_skipped; }

    // After flush: replaces provisional ids of this buffer in VF_FIELD_ENTITY fields of `n` values
    // of `type` with the real ids (ids of other buffers become 0). Used for events of the task.
    void resolve_entity_fields(const reflect::TypeInfo& type, u8* values, u32 n) const;

  private:
    enum class OpKind : u8 { Spawn, Destroy, Set, Remove };
    static constexpr usize kNoData = ~usize(0);
    struct Op {
        OpKind kind;
        u32 n;          // entity count
        u32 comp_count; // Spawn: number of components; Set/Remove: 1; Destroy: 0
        usize comps;    // offset into m_comps
        usize entities; // offset into m_entities
    };
    struct OpComponent {
        const ComponentEntry* component;
        usize data; // offset of n values in m_data, or kNoData (tag, or spawn with defaults)
    };

    usize push_data(const void* src, usize size);
    VfEntity resolve(VfEntity e) const;
    void fix_entity_fields(const ComponentEntry& c, u8* values, u32 n) const;

    World* m_world = nullptr;
    u32 m_slot = 0;
    bool m_immediate = false;
    std::vector<Op> m_ops;
    std::vector<OpComponent> m_comps;
    std::vector<VfEntity> m_entities;
    std::vector<u8> m_data;
    std::vector<VfEntity> m_resolved; // provisional index -> real id (filled during flush)
    u32 m_provisional = 0;            // provisional ids issued since reset
    u64 m_skipped = 0;
};

} // namespace vf::ecs
