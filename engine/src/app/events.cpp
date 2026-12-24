#include "app/events.h"

#include "core/assert.h"
#include "core/log.h"

#include <algorithm>
#include <cstring>

namespace vf {

EventRegistry::~EventRegistry() {
    for (EventChannel* c : m_channels) {
        delete c;
    }
}

VfResult EventRegistry::add(const VfTypeDesc& desc, u32 capacity, VfEventId* out_id, std::string* error) {
    reflect::TypeInfo type;
    if (const VfResult r = reflect::type_from_desc(desc, &type, error); r != VF_OK) {
        return r;
    }
    if (type.align > 16) {
        *error = "event '" + type.name + "' needs alignment " + std::to_string(type.align) + " (at most 16)";
        return VF_ERR_INVALID_ARG;
    }
    if (capacity == 0) {
        capacity = kDefaultCapacity;
    }
    if (capacity > kMaxCapacity) {
        *error = "event '" + type.name + "': capacity " + std::to_string(capacity) + " exceeds " +
                 std::to_string(kMaxCapacity);
        return VF_ERR_INVALID_ARG;
    }

    EventChannel* c = find(type.name);
    if (c) {
        if (!reflect::same_layout(c->type, type) && c->count > 0) {
            VF_INFO("events", "event '{}' layout changed: {} retained events dropped", type.name, c->count);
            c->data.clear();
            c->count = 0;
            c->batches.clear();
        }
    } else {
        c = new EventChannel();
        c->id = static_cast<VfEventId>(m_channels.size() + 1);
        m_channels.push_back(c);
    }
    c->type = std::move(type);
    c->capacity = capacity;
    // Two ticks of events at full capacity: no allocations in steady state.
    c->data.reserve(static_cast<usize>(capacity) * 2 * c->type.size);
    c->batches.reserve(32);
    if (out_id) {
        *out_id = c->id;
    }
    return VF_OK;
}

EventChannel* EventRegistry::find(std::string_view name) {
    for (EventChannel* c : m_channels) {
        if (c->type.name == name) {
            return c;
        }
    }
    return nullptr;
}

EventChannel* EventRegistry::get(VfEventId id) {
    return id >= 1 && id <= m_channels.size() ? m_channels[id - 1] : nullptr;
}

const EventChannel* EventRegistry::get(VfEventId id) const {
    return id >= 1 && id <= m_channels.size() ? m_channels[id - 1] : nullptr;
}

void EventRegistry::begin_tick(u64 tick) {
    for (EventChannel* c : m_channels) {
        c->sent_this_tick = 0;
        // Keep the batches of the previous and the current tick.
        usize drop = 0;
        u32 dropped_events = 0;
        while (drop < c->batches.size() && c->batches[drop].tick + 1 < tick) {
            dropped_events += c->batches[drop].count;
            ++drop;
        }
        if (drop == 0) {
            continue;
        }
        const usize bytes = static_cast<usize>(dropped_events) * c->type.size;
        c->data.erase(c->data.begin(), c->data.begin() + static_cast<std::ptrdiff_t>(bytes));
        c->count -= dropped_events;
        c->batches.erase(c->batches.begin(), c->batches.begin() + static_cast<std::ptrdiff_t>(drop));
        for (EventChannel::Batch& b : c->batches) {
            b.first -= dropped_events;
        }
    }
}

void EventRegistry::drop_all() {
    for (EventChannel* c : m_channels) {
        c->data.clear();
        c->count = 0;
        c->batches.clear();
        c->last_warn_tick = 0; // ticks may start again from a smaller one
    }
}

void EventRegistry::begin_merge(u64 tick) {
    m_merging = true;
    m_merged_any = false;
    m_merge_tick = tick;
}

u32 EventRegistry::append(EventChannel& c, const void* data, u32 n) {
    VF_ASSERT(m_merging, "EventRegistry::append outside begin_merge/end_merge");
    const u32 room = c.capacity > c.sent_this_tick ? c.capacity - c.sent_this_tick : 0;
    const u32 take = std::min(n, room);
    if (take < n) {
        c.dropped_total += n - take;
        if (c.last_warn_tick == 0 || m_merge_tick >= c.last_warn_tick + 600) {
            c.last_warn_tick = m_merge_tick;
            VF_WARN("events",
                    "event '{}': more than {} events in tick {}, {} dropped (raise the capacity "
                    "in app.event or send fewer events)",
                    c.type.name, c.capacity, m_merge_tick, n - take);
        }
    }
    if (take == 0) {
        return 0;
    }
    const u64 gen = m_gen + 1;
    if (c.batches.empty() || c.batches.back().gen != gen) {
        c.batches.push_back(EventChannel::Batch{gen, m_merge_tick, c.count, 0});
    }
    const usize bytes = static_cast<usize>(take) * c.type.size;
    if (bytes > 0) {
        const auto* src = static_cast<const u8*>(data);
        c.data.insert(c.data.end(), src, src + bytes);
    }
    c.batches.back().count += take;
    c.count += take;
    c.sent_this_tick += take;
    c.sent_total += take;
    m_merged_any = true;
    return take;
}

void EventRegistry::end_merge() {
    if (m_merged_any) {
        ++m_gen;
    }
    m_merging = false;
}

const u8* EventRegistry::read(const EventChannel& c, u64 after, u32* out_count) const {
    // Batches are ordered by generation; find the first one newer than `after`.
    usize i = c.batches.size();
    while (i > 0 && c.batches[i - 1].gen > after) {
        --i;
    }
    if (i == c.batches.size()) {
        *out_count = 0;
        return c.data.data();
    }
    const u32 first = c.batches[i].first;
    *out_count = c.count - first;
    return c.data.data() + static_cast<usize>(first) * c.type.size;
}

} // namespace vf
