#include "app/DeviceBuffer.hpp"

namespace procglass {
bool DeviceBuffer::create(VkDevice device, const VkPhysicalDeviceMemoryProperties& properties, VkDeviceSize bytes,
                          VkBufferUsageFlags usage, VkMemoryPropertyFlags required) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = bytes;
    info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device, &info, nullptr, &handle) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, handle, &req);
    for (unsigned i = 0; i < properties.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (properties.memoryTypes[i].propertyFlags & required) != required)
            continue;
        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = i;
        if (vkAllocateMemory(device, &alloc, nullptr, &memory) != VK_SUCCESS)
            continue;
        if (vkBindBufferMemory(device, handle, memory, 0) == VK_SUCCESS)
            return true;
        vkFreeMemory(device, memory, nullptr);
        memory = {};
    }
    destroy(device);
    return false;
}
void DeviceBuffer::destroy(VkDevice device) {
    vkDestroyBuffer(device, handle, nullptr);
    vkFreeMemory(device, memory, nullptr);
    handle = {};
    memory = {};
}
} // namespace procglass
