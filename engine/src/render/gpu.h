#pragma once

#include "core/types.h"
#include "render/vk.h"

#include <VkBootstrap.h>
#include <string>
#include <string_view>
#include <vector>

// Vulkan instance, device and allocator (docs/architecture/05-rendering.md, ADR-004, ADR-033).
// Requires Vulkan 1.3 with dynamic rendering, synchronization2, buffer device address and
// descriptor indexing. A discrete GPU is preferred over an integrated one.
namespace vf::render {

struct GpuInfo {
    std::string device_name;
    std::string device_type; // discrete, integrated, virtual, cpu, other
    std::string driver;      // driver name and info
    u32 api_version = 0;     // VK_MAKE_API_VERSION
    u32 vendor_id = 0, device_id = 0;
    bool validation = false; // validation layers are on (dev builds with the Vulkan SDK installed)
    u32 device_count = 0;    // physical devices seen
};

class Gpu {
  public:
    Gpu() = default;
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;
    ~Gpu() { destroy(); }

    // Step 1: instance (with the window system's extensions, or none for offscreen use).
    bool create_instance(const std::vector<const char*>& extensions, bool validation, std::string* error);
    // Step 2: device; with `surface` the chosen queue must present to it.
    // `name`: a part of the name of the card to take; empty: the best one.
    bool create_device(VkSurfaceKHR surface, std::string_view name, std::string* error);
    void destroy();

    // After VK_ERROR_DEVICE_LOST: what the driver says about it, "" if nothing.
    std::string fault() const;
    bool ready() const { return m_device != VK_NULL_HANDLE; }
    VkInstance instance() const { return m_instance; }
    VkPhysicalDevice physical() const { return m_physical; }
    VkDevice device() const { return m_device; }
    VkQueue queue() const { return m_queue; }
    u32 queue_family() const { return m_queue_family; }
    VmaAllocator allocator() const { return m_allocator; }
    const GpuInfo& info() const { return m_info; }

  private:
    vkb::Instance m_vkb_instance; // what the device selector needs (headless flag, versions)
    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    bool m_tells_faults = false; // VK_EXT_device_fault
    u32 m_queue_family = 0;
    VmaAllocator m_allocator = VK_NULL_HANDLE;
    GpuInfo m_info;
};

} // namespace vf::render
