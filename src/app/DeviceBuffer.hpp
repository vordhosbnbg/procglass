#pragma once
#include <volk.h>

namespace procglass {
// The renderer waits for outstanding submissions before destroying device-local storage.
struct DeviceBuffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    bool create(VkDevice device, const VkPhysicalDeviceMemoryProperties& properties, VkDeviceSize bytes,
                VkBufferUsageFlags usage, VkMemoryPropertyFlags required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    void destroy(VkDevice device);
};
} // namespace procglass
