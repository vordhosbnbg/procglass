#pragma once
#include "app/ChartLayer.hpp"
#include "app/DeviceBuffer.hpp"
#include <array>
#include <span>
#include <vector>

namespace procglass {
// Only the plot layer streams through the ImGui backend on a retained overview. Ordinary
// window commands still use its pipeline, font textures, sampler, vertex format and blending.
class VulkanUi {
  public:
    VulkanUi(VkPhysicalDevice physical, VkDevice device);
    ~VulkanUi();
    VulkanUi(const VulkanUi&) = delete;
    VulkanUi& operator=(const VulkanUi&) = delete;
    ImDrawData& prepare(VkCommandBuffer command, ImDrawData& data, ChartLayer& layers);

  private:
    struct Mirror {
        std::vector<std::uint32_t> words;
        std::size_t dirtyBegin{}, dirtyEnd{};
        void write(std::size_t offset, const void* src, std::size_t bytes);
        std::size_t upload(VkCommandBuffer command, VkBuffer buffer, std::size_t base);
    };
    struct Batch {
        const ImDrawList* list{};
        VkBuffer buffer{};
        VkDeviceSize vertices{}, indices{};
    };
    static void draw(const ImDrawList*, const ImDrawCmd* cmd);
    bool collect(ImDrawData& data, ChartLayer& layers);
    void barrier(VkCommandBuffer command, bool before) const;
    static constexpr std::size_t windowBytes = 256 * 1024, numberBytes = 128 * 1024;
    VkDevice device_;
    VkPhysicalDeviceMemoryProperties memory_{};
    DeviceBuffer storage_;
    Mirror window_, numbers_;
    std::array<Batch, 32> batches_{};
    unsigned count_{};
    int frame_{-1};
    std::uint64_t numbersAt_{};
    ImDrawList before_, after_;
    ImDrawData output_;
};
} // namespace procglass
