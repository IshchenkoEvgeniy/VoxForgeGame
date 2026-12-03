#include "core/memory.h"

#include <atomic>
#include <cstdlib>
#include <malloc.h>

namespace vf::mem {
namespace {

struct Counters {
    std::atomic<u64> bytes{0};
    std::atomic<u64> allocations{0};
};

Counters g_counters[static_cast<u32>(Tag::Count)];

Counters& counters(Tag tag) {
    const u32 i = static_cast<u32>(tag);
    return g_counters[i < static_cast<u32>(Tag::Count) ? i : 0];
}

} // namespace

void* alloc(usize size, usize align, Tag tag) {
    if (align < alignof(std::max_align_t)) {
        align = alignof(std::max_align_t);
    }
    void* p = _aligned_malloc(size, align);
    if (p) {
        Counters& c = counters(tag);
        c.bytes.fetch_add(size, std::memory_order_relaxed);
        c.allocations.fetch_add(1, std::memory_order_relaxed);
    }
    return p;
}

void free(void* ptr, usize size, Tag tag) {
    if (!ptr) {
        return;
    }
    Counters& c = counters(tag);
    c.bytes.fetch_sub(size, std::memory_order_relaxed);
    c.allocations.fetch_sub(1, std::memory_order_relaxed);
    _aligned_free(ptr);
}

TagStats stats(Tag tag) {
    Counters& c = counters(tag);
    return {c.bytes.load(std::memory_order_relaxed), c.allocations.load(std::memory_order_relaxed)};
}

const char* tag_name(Tag tag) {
    switch (tag) {
    case Tag::General:
        return "general";
    case Tag::Core:
        return "core";
    case Tag::World:
        return "world";
    case Tag::Mesh:
        return "mesh";
    case Tag::Nav:
        return "nav";
    case Tag::Render:
        return "render";
    case Tag::Game:
        return "game";
    case Tag::Count:
        break;
    }
    return "unknown";
}

} // namespace vf::mem
