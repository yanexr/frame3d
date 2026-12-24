#pragma once

#include <frame3d/frame3d.hpp>
#include <vulkan/vulkan_core.h>

namespace frame3d::detail {
std::string preferred_device(Device);
Device kind(VkPhysicalDeviceType);
Adapter describe(VkPhysicalDevice);
}
