#pragma once
#include <volk.h>

namespace procglass {
// The renderer waits for outstanding submissions before destroying device-local storage.
struct DeviceBuffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    bool create(VkDevice device, const VkPhysicalDeviceMemoryProperties& properties, VkDeviceSize bytes,
                VkBufferUsageFlags usage);
    void destroy(VkDevice device);
};
} // namespace procglass
