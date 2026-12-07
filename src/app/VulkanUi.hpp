#pragma once
#include "app/ChartLayer.hpp"
#include "app/DeviceBuffer.hpp"
#include <array>
#include <span>
#include <vector>

namespace procglass {
struct FrameResources;
// Window geometry survives submissions. Each swapchain image owns its writable plot
// vertices. ImGui interprets all draw commands, including texture and scissor changes.
class VulkanUi {
  public:
    VulkanUi(VkPhysicalDevice physical, VkDevice device);
    ~VulkanUi();
    VulkanUi(const VulkanUi&) = delete;
    VulkanUi& operator=(const VulkanUi&) = delete;
    void placeTooltip(ImDrawData& data, const ChartLayer& layers);
    void restoreTooltip();
    ImDrawData& prepare(VkCommandBuffer command, ImDrawData& data, ChartLayer& layers, FrameResources& frame);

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
    bool stream(FrameResources& frame, ImDrawList& list);
    static void commands(ImDrawList& out, Batch& batch);
    static void forward(const ImDrawList*, const ImDrawCmd* cmd);
    static void translateTooltip(const ImDrawList*, const ImDrawCmd* cmd);
    static void bind(const ImDrawList*, const ImDrawCmd* cmd);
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
    Batch moving_{};
    ImDrawList before_, after_, plotCommands_;
    ImDrawData output_;
    ImVector<ImDrawCmd> tooltipCommands_;
    ImDrawList *translated_{}, *tooltipPacket_{};
    int tooltipCommandBase_{}, tooltipFrame_{-1};
    ImVec2 translation_{}, preparedOffset_{}, collectedOffset_{};
};
} // namespace procglass
