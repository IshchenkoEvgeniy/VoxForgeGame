#include "render/gpu.h"

#include "core/log.h"

#include <format>

namespace vf::render {
namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL on_validation(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    const char* msg = data && data->pMessage ? data->pMessage : "";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        VF_ERROR("vulkan", "{}", msg);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        VF_WARN("vulkan", "{}", msg);
    }
    return VK_FALSE;
}

const char* type_name(VkPhysicalDeviceType t) {
    switch (t) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return "cpu";
    default:
        return "other";
    }
}

} // namespace

const char* vk_result_name(VkResult r) {
    switch (r) {
    case VK_SUCCESS:
        return "VK_SUCCESS";
    case VK_NOT_READY:
        return "VK_NOT_READY";
    case VK_TIMEOUT:
        return "VK_TIMEOUT";
    case VK_SUBOPTIMAL_KHR:
        return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:
        return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:
        return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_SURFACE_LOST_KHR:
        return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR:
        return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return "VK_ERROR_EXTENSION_NOT_PRESENT";
    default:
        return "VkResult (other)";
    }
}

bool Gpu::create_instance(const std::vector<const char*>& extensions, bool validation, std::string* error) {
    if (volkInitialize() != VK_SUCCESS) {
        *error = "Vulkan is not available (vulkan-1.dll not found): install a GPU driver with Vulkan 1.3";
        return false;
    }
    vkb::InstanceBuilder builder(vkGetInstanceProcAddr);
    builder.set_app_name("VoxForge").set_engine_name("VoxForge").require_api_version(1, 3, 0);
    if (extensions.empty()) {
        builder.set_headless(true);
    }
    for (const char* ext : extensions) {
        builder.enable_extension(ext);
    }
    if (validation) {
        auto sys = vkb::SystemInfo::get_system_info(vkGetInstanceProcAddr);
        if (sys && sys->validation_layers_available) {
            builder.request_validation_layers(true).set_debug_callback(on_validation);
            m_info.validation = true;
        } else {
            VF_INFO("render", "Vulkan validation layers not installed (Vulkan SDK): running without them");
        }
    }
    auto inst = builder.build();
    if (!inst) {
        *error = std::format("cannot create a Vulkan 1.3 instance: {} (update the GPU driver)",
                             inst.error().message());
        return false;
    }
    m_vkb_instance = *inst;
    m_instance = inst->instance;
    m_messenger = inst->debug_messenger;
    volkLoadInstance(m_instance);
    return true;
}

bool Gpu::create_device(VkSurfaceKHR surface, std::string_view name, std::string* error) {
    VkPhysicalDeviceVulkan13Features f13{};
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    // What the compiled shaders declare as capabilities. NVIDIA draws without asking, an AMD card is lost.
    f13.shaderDemoteToHelperInvocation = VK_TRUE; // discard
    VkPhysicalDeviceVulkan11Features f11{};
    f11.shaderDrawParameters = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12{};
    f12.bufferDeviceAddress = VK_TRUE;
    f12.descriptorIndexing = VK_TRUE;
    f12.runtimeDescriptorArray = VK_TRUE;
    f12.descriptorBindingPartiallyBound = VK_TRUE;
    f12.scalarBlockLayout = VK_TRUE;

    vkb::PhysicalDeviceSelector selector(m_vkb_instance);
    VkPhysicalDeviceFeatures f10{};
    f10.multiDrawIndirect = VK_TRUE;         // the whole world in one call
    f10.drawIndirectFirstInstance = VK_TRUE; // which chunk a draw belongs to
    f10.shaderInt64 = VK_TRUE;               // pointers compared with null
    selector.set_minimum_version(1, 3)
        .set_required_features(f10)
        .set_required_features_13(f13)
        .set_required_features_12(f12)
        .set_required_features_11(f11)
        .prefer_gpu_device_type(vkb::PreferredDeviceType::discrete)
        .allow_any_gpu_device_type(true);
    if (surface != VK_NULL_HANDLE) {
        selector.set_surface(surface);
    } else {
        selector.defer_surface_initialization().require_present(false);
    }
    auto found = selector.select_devices(); // the best first
    if (!found) {
        *error = std::format(
            "no GPU with Vulkan 1.3, dynamic rendering, synchronization2, buffer device address and "
            "descriptor indexing: {}",
            found.error().message());
        return false;
    }
    const auto lower = [](std::string_view s) {
        std::string out(s);
        for (char& c : out) {
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        }
        return out;
    };
    const vkb::PhysicalDevice* phys = nullptr;
    std::string names;
    for (const vkb::PhysicalDevice& d : *found) {
        names += (names.empty() ? "" : ", ") + d.name;
        if (!phys && lower(d.name).find(lower(name)) != std::string::npos) {
            phys = &d;
        }
    }
    if (!phys) {
        *error = std::format("no graphics card with '{}' in its name; there are: {}", name, names);
        return false;
    }
    vkb::PhysicalDevice chosen = *phys;
    VkPhysicalDeviceFaultFeaturesEXT faults{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
    faults.deviceFault = VK_TRUE;
    m_tells_faults = chosen.enable_extension_if_present(VK_EXT_DEVICE_FAULT_EXTENSION_NAME) &&
                     chosen.enable_extension_features_if_present(faults);
    vkb::DeviceBuilder device_builder(chosen);
    auto dev = device_builder.build();
    if (!dev) {
        *error = std::format("cannot create the Vulkan device: {}", dev.error().message());
        return false;
    }
    m_physical = phys->physical_device;
    m_device = dev->device;
    volkLoadDevice(m_device);
    auto queue = dev->get_queue(vkb::QueueType::graphics);
    auto family = dev->get_queue_index(vkb::QueueType::graphics);
    if (!queue || !family) {
        *error = "the GPU has no graphics queue";
        return false;
    }
    m_queue = *queue;
    m_queue_family = *family;

    VmaVulkanFunctions funcs{};
    funcs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    funcs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo ai{};
    ai.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    ai.vulkanApiVersion = VK_API_VERSION_1_3;
    ai.physicalDevice = m_physical;
    ai.device = m_device;
    ai.instance = m_instance;
    ai.pVulkanFunctions = &funcs;
    if (const VkResult r = vmaCreateAllocator(&ai, &m_allocator); r != VK_SUCCESS) {
        *error = std::format("cannot create the GPU memory allocator: {}", vk_result_name(r));
        return false;
    }

    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext = &driver;
    vkGetPhysicalDeviceProperties2(m_physical, &props);
    m_info.device_name = props.properties.deviceName;
    m_info.device_type = type_name(props.properties.deviceType);
    m_info.driver = std::format("{} {}", driver.driverName, driver.driverInfo);
    m_info.api_version = props.properties.apiVersion;
    m_info.vendor_id = props.properties.vendorID;
    m_info.device_id = props.properties.deviceID;
    vkEnumeratePhysicalDevices(m_instance, &m_info.device_count, nullptr);
    VF_INFO("render", "GPU: {} ({}), Vulkan {}.{}.{}, {}", m_info.device_name, m_info.device_type,
            VK_API_VERSION_MAJOR(m_info.api_version), VK_API_VERSION_MINOR(m_info.api_version),
            VK_API_VERSION_PATCH(m_info.api_version), m_info.driver);
    return true;
}

std::string Gpu::fault() const {
    if (!m_tells_faults || !vkGetDeviceFaultInfoEXT) {
        return {};
    }
    VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    if (vkGetDeviceFaultInfoEXT(m_device, &counts, nullptr) != VK_SUCCESS) {
        return {};
    }
    std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendor(counts.vendorInfoCount);
    counts.vendorBinarySize = 0;
    VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
    info.pAddressInfos = addresses.data();
    info.pVendorInfos = vendor.data();
    if (vkGetDeviceFaultInfoEXT(m_device, &counts, &info) < 0) {
        return {};
    }
    std::string s = info.description;
    for (const VkDeviceFaultAddressInfoEXT& a : addresses) {
        s += std::format("; address {:#x} within {:#x}, type {}", a.reportedAddress, a.addressPrecision,
                         static_cast<int>(a.addressType));
    }
    for (const VkDeviceFaultVendorInfoEXT& v : vendor) {
        s += std::format("; {} {:#x} {:#x}", v.description, v.vendorFaultCode, v.vendorFaultData);
    }
    return s;
}

void Gpu::destroy() {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }
    if (m_allocator != VK_NULL_HANDLE) {
        vmaDestroyAllocator(m_allocator);
        m_allocator = VK_NULL_HANDLE;
    }
    if (m_device != VK_NULL_HANDLE) {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }
    if (m_messenger != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
        m_messenger = VK_NULL_HANDLE;
    }
    if (m_instance != VK_NULL_HANDLE) {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }
    m_physical = VK_NULL_HANDLE;
    m_queue = VK_NULL_HANDLE;
}

} // namespace vf::render
