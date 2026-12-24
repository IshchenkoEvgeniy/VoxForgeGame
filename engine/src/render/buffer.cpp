#include "render/buffer.h"

#include <format>

namespace vf::render {
namespace {

// Structures in buffers hold pointers and vectors, and shaders read them as aligned. The driver only asks
// for what a descriptor needs: 4 bytes on AMD, too few for a pointer.
constexpr VkDeviceSize kAlignment = 256;

} // namespace

bool HostBuffer::create(const Gpu& gpu, usize bytes, VkBufferUsageFlags usage, std::string* error,
                        bool readback) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = bytes;
    bi.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = (readback ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                         : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT) |
               VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    const VkResult r =
        vmaCreateBufferWithAlignment(gpu.allocator(), &bi, &ai, kAlignment, &buffer, &allocation, &info);
    if (r != VK_SUCCESS) {
        *error = std::format("cannot allocate a {} KB GPU buffer: {}", bytes / 1024, vk_result_name(r));
        return false;
    }
    mapped = static_cast<u8*>(info.pMappedData);
    size = bytes;
    VkBufferDeviceAddressInfo ad{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    ad.buffer = buffer;
    address = vkGetBufferDeviceAddress(gpu.device(), &ad);
    return true;
}

bool HostBuffer::create_device(const Gpu& gpu, usize bytes, VkBufferUsageFlags usage, std::string* error) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = bytes;
    bi.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    const VkResult r =
        vmaCreateBufferWithAlignment(gpu.allocator(), &bi, &ai, kAlignment, &buffer, &allocation, nullptr);
    if (r != VK_SUCCESS) {
        *error = std::format("cannot allocate a {} KB GPU buffer: {}", bytes / 1024, vk_result_name(r));
        return false;
    }
    size = bytes;
    VkBufferDeviceAddressInfo ad{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    ad.buffer = buffer;
    address = vkGetBufferDeviceAddress(gpu.device(), &ad);
    return true;
}

void HostBuffer::destroy(const Gpu& gpu) {
    if (buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(gpu.allocator(), buffer, allocation);
    }
    *this = HostBuffer{};
}

void HostBuffer::flush(const Gpu& gpu, usize offset, usize bytes) const {
    if (bytes != 0) {
        vmaFlushAllocation(gpu.allocator(), allocation, offset, bytes);
    }
}

void RangeAllocator::reset(u32 capacity) {
    m_free.clear();
    m_deferred.clear();
    m_capacity = capacity;
    m_used = 0;
    if (capacity != 0) {
        m_free.emplace(0u, capacity);
    }
}

u32 RangeAllocator::alloc(u32 words) {
    for (auto it = m_free.begin(); it != m_free.end(); ++it) {
        if (it->second < words) {
            continue;
        }
        const u32 offset = it->first, rest = it->second - words;
        m_free.erase(it);
        if (rest != 0) {
            m_free.emplace(offset + words, rest);
        }
        m_used += words;
        return offset;
    }
    return ~0u;
}

void RangeAllocator::free_later(u32 offset, u32 words, u64 frame) {
    m_deferred.push_back({offset, words, frame});
}

void RangeAllocator::release_until(u64 completed_frame) {
    usize keep = 0;
    for (const Deferred& d : m_deferred) {
        if (d.frame <= completed_frame) {
            free_now(d.offset, d.words);
        } else {
            m_deferred[keep++] = d;
        }
    }
    m_deferred.resize(keep);
}

void RangeAllocator::free_now(u32 offset, u32 words) {
    m_used -= words;
    auto next = m_free.lower_bound(offset);
    if (next != m_free.end() && offset + words == next->first) { // merge with the following range
        words += next->second;
        next = m_free.erase(next);
    }
    if (next != m_free.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == offset) { // merge with the preceding range
            prev->second += words;
            return;
        }
    }
    m_free.emplace(offset, words);
}

} // namespace vf::render

namespace vf::render {

void HostBuffer::invalidate(const Gpu& gpu) const {
    vmaInvalidateAllocation(gpu.allocator(), allocation, 0, VK_WHOLE_SIZE);
}

} // namespace vf::render
