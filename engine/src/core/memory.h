#pragma once

#include "core/types.h"

// Tagged allocation with per-tag counters (docs/architecture/07-threading-memory.md).
// Phase 0: thin wrapper over the CRT aligned allocator. Arenas/pools/mimalloc come later.
namespace vf::mem {

enum class Tag : u32 { General = 0, Core, World, Mesh, Nav, Render, Game, Count };

void* alloc(usize size, usize align, Tag tag);
void free(void* ptr, usize size, Tag tag);

struct TagStats {
    u64 bytes;
    u64 allocations;
};
TagStats stats(Tag tag);
const char* tag_name(Tag tag);

} // namespace vf::mem
