#pragma once
#include "app/DeviceBuffer.hpp"
#include "app/DrawPlan.hpp"
#include "app/PresentDamage.hpp"

namespace procglass {
struct FrameResources;
class Swapchain;
VkClearValue canvasClear(ImU32 canvas);
struct ImageDrawing {
    VkCommandPool pool{};
    std::array<VkCommandBuffer, 2> commands{};
    ScrollFrame scroll;
    bool scrollRecorded{};
    VkDescriptorPool descriptors{};
    VkDescriptorSet parameters{};
    DeviceBuffer buffer;
    void* mapped{};
    std::size_t capacity{};
    std::uint64_t epoch{};
    ImU32 canvas{};
    std::array<unsigned, 2> viewport{};
    std::vector<DrawPlan::Bindings> bindings;
    std::vector<DrawPlan::GridClear> grids;
    void destroy(VkDevice device);
};

class CachedDrawing {
  public:
    bool initialize(VkPhysicalDevice physical, VkDevice device, uint32_t family, VkRenderPass pass);
    void destroy();
    void invalidate() {
        ++epoch_;
    }
    VkCommandBuffer prepare(FrameResources& frame, const Swapchain& target, const DrawPlan& plan, ImU32 canvas,
                            ScrollFrame scroll);

  private:
    bool allocate(ImageDrawing& image, std::size_t count, bool canScroll);
    VkDevice device_{};
    uint32_t family_{};
    std::uint64_t epoch_{1};
    VkPhysicalDeviceMemoryProperties memory_{};
    std::array<VkDescriptorSetLayout, 3> sets_{};
    VkPipelineLayout layout_{};
    VkSampler sampler_{};
    VkDescriptorPool descriptors_{};
    VkDescriptorSet samplerSet_{};
    VkPipeline mesh_{}, scalar_{};
};
} // namespace procglass
