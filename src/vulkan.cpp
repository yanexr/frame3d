#include "vulkan.hpp"

#include <algorithm>
#include <stdexcept>

namespace frame3d::detail {

Device kind(VkPhysicalDeviceType type) {
    return type == VK_PHYSICAL_DEVICE_TYPE_CPU ? Device::software : Device::hardware;
}

Adapter describe(VkPhysicalDevice device) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device, &properties);
    return {properties.deviceName, kind(properties.deviceType)};
}

std::string preferred_device(Device requested) {
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "Frame3D";
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &application;
    VkInstance instance{};
    if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) {
        throw std::runtime_error("Vulkan could not start. Install a Vulkan driver or use the Frame3D CPU image.");
    }
    struct Instance {
        VkInstance value;
        ~Instance() { vkDestroyInstance(value, nullptr); }
    } scope{instance};
    std::uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || !count) {
        throw std::runtime_error("no Vulkan adapter is available");
    }
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS) {
        throw std::runtime_error("cannot enumerate Vulkan adapters");
    }
    std::string name;
    int best_rank = -1;
    for (const auto device : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_1 ||
            (requested != Device::automatic && requested != kind(properties.deviceType))) continue;
        std::uint32_t family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(family_count);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, families.data());
        if (std::none_of(families.begin(), families.end(), [](const auto& family) {
                return family.queueCount && (family.queueFlags & VK_QUEUE_GRAPHICS_BIT);
            })) continue;
        const int rank = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2
            : kind(properties.deviceType) == Device::hardware ? 1 : 0;
        if (rank > best_rank) {
            best_rank = rank;
            name = properties.deviceName;
        }
    }
    if (name.empty()) {
        throw std::runtime_error(requested == Device::hardware ? "no compatible hardware Vulkan adapter is available"
            : requested == Device::software ? "no compatible software Vulkan adapter is available"
            : "no compatible Vulkan graphics adapter is available");
    }
    return name;
}

} // namespace frame3d::detail
