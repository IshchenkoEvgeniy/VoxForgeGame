#pragma once

// Vulkan for the engine: function pointers come from volk (no Vulkan SDK at build or run time,
// vulkan-1.dll ships with the GPU driver). Include this instead of <vulkan/vulkan.h>.
#include <vk_mem_alloc.h>
#include <volk.h>

namespace vf::render {

// "VK_ERROR_OUT_OF_DATE_KHR" etc. for logs and errors.
const char* vk_result_name(VkResult r);

} // namespace vf::render
