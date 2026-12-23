#pragma once

#include "core/types.h"
#include "render/gpu.h"

#include <map>
#include <string>
#include <vector>

namespace vf::render {

// A persistently mapped buffer the shaders read through its device address (buffer device
// address, no descriptor sets). VMA prefers device-local memory the CPU can write (ReBAR).
constexpr u32 kMostQuads = 1u << 18; // of one indexed draw: what the index buffer of the renderer holds

struct HostBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    u8* mapped = nullptr;
    VkDeviceAddress address = 0;
    usize size = 0;

    // readback: memory the CPU reads fast (cached), for GPU -> CPU copies.
    bool create(const Gpu& gpu, usize bytes, VkBufferUsageFlags usage, std::string* error,
                bool readback = false);
    // GPU memory the CPU never touches (mapped stays null).
    bool create_device(const Gpu& gpu, usize bytes, VkBufferUsageFlags usage, std::string* error);
    void invalidate(const Gpu& gpu) const; // before CPU reads of a readback buffer
    void destroy(const Gpu& gpu);
    // After CPU writes: makes [offset, offset + bytes) visible to the GPU (no-op if coherent).
    void flush(const Gpu& gpu, usize offset, usize bytes) const;
};

// First-fit range allocator over u32 words with coalescing; frees are deferred until the GPU is
// done with the frames that may still read the range.
class RangeAllocator {
  public:
    void reset(u32 capacity);
    // Returns the offset, or ~0u if no free range is large enough.
    u32 alloc(u32 words);
    void free_later(u32 offset, u32 words, u64 frame);
    void release_until(u64 completed_frame); // frees ranges whose frame is completed
    u32 capacity() const { return m_capacity; }
    u32 used() const { return m_used; }

  private:
    void free_now(u32 offset, u32 words);
    std::map<u32, u32> m_free; // offset -> words
    struct Deferred {
        u32 offset, words;
        u64 frame;
    };
    std::vector<Deferred> m_deferred;
    u32 m_capacity = 0, m_used = 0;
};

} // namespace vf::render
