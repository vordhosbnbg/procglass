#pragma once
#include "app/ChartLayer.hpp"
#include "app/DeviceBuffer.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <vector>

namespace procglass {
struct FrameResources;
class DrawPlan;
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
    void prepareFallback(const ImDrawData& packet);
    static bool retiringTextures(const ImDrawData& packet) {
        return packet.Textures && std::ranges::any_of(*packet.Textures, [](const auto* texture) {
                   return texture->Status == ImTextureStatus_WantDestroy ||
                          texture->Status == ImTextureStatus_Destroyed;
               });
    }
    bool describe(DrawPlan& plan, const ImDrawData& packet) const;
    bool needsUpload() const {
        return window_.dirtyEnd || numbers_.dirtyEnd;
    }
    void upload(VkCommandBuffer command);
    ImDrawData& prepare(ImDrawData& data, ChartLayer& layers, FrameResources& frame);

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
    std::uint64_t numbersAt_{}, tooltipAt_{}, preparedTooltip_{};
    Batch moving_{};
    ImDrawList before_, after_, plotCommands_;
    ImDrawData output_;
    ImVector<ImDrawCmd> tooltipCommands_;
    ImDrawList* translated_{};
    bool collectedTooltip_{};
    ImVec2 translation_{};
};
} // namespace procglass
