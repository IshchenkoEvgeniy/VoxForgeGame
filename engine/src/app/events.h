#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "reflect/reflect.h"

#include <string>
#include <string_view>
#include <vector>

namespace vf {

// Typed event channels (docs/architecture/03-ecs-and-simulation.md, "События"; ADR-028).
//
// Systems send events into their task; the sync point after the phase merges them into the
// channel in task order, so the order of events never depends on threads. A merge gets a new
// generation; a system reads the events merged after its previous run (all of them are visible
// from the next phase on, for two ticks). During a phase channels are read-only, which makes reads
// from any number of tasks safe.
struct EventChannel {
    struct Batch {
        u64 gen;   // generation of the merge that produced it
        u64 tick;  // tick of the merge
        u32 first; // index of the first event in `data`
        u32 count;
    };
    VfEventId id = 0;
    reflect::TypeInfo type;
    u32 capacity = 0;     // events accepted per tick; the rest are dropped with a warning
    std::vector<u8> data; // retained events, contiguous, in merge order
    u32 count = 0;        // events in `data`
    std::vector<Batch> batches;
    u32 sent_this_tick = 0;
    u64 sent_total = 0;
    u64 dropped_total = 0;
    u64 last_warn_tick = 0;
};

class EventRegistry {
  public:
    static constexpr u32 kDefaultCapacity = 1024;
    static constexpr u32 kMaxCapacity = 1u << 20;

    // New name: create the channel. Existing name (hot reload): keep retained events if the layout
    // is unchanged, otherwise drop them (events are transient, they are never migrated).
    VfResult add(const VfTypeDesc& desc, u32 capacity, VfEventId* out_id, std::string* error);

    EventChannel* find(std::string_view name);
    EventChannel* get(VfEventId id);
    const EventChannel* get(VfEventId id) const;
    const std::vector<EventChannel*>& all() const { return m_channels; }

    // Tick start: forgets events older than the previous tick and resets per-tick capacity.
    void begin_tick(u64 tick);

    // Forgets all retained events: the world was replaced.
    void drop_all();

    // Generation of the latest merge (0 = none yet).
    u64 generation() const { return m_gen; }

    // Merging (main thread, outside phases): every append between begin_merge and end_merge
    // shares one generation. Returns how many events were accepted (capacity).
    void begin_merge(u64 tick);
    u32 append(EventChannel& c, const void* data, u32 n);
    void end_merge();

    // Events of `c` merged after generation `after`: one contiguous span.
    const u8* read(const EventChannel& c, u64 after, u32* out_count) const;

    ~EventRegistry();

  private:
    std::vector<EventChannel*> m_channels; // index = id - 1; stable addresses
    u64 m_gen = 0;
    u64 m_merge_tick = 0;
    bool m_merging = false;
    bool m_merged_any = false;
};

} // namespace vf
