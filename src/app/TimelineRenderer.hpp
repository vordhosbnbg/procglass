#pragma once

#include "app/ChartLayer.hpp"
#include "app/DisplayFrameClock.hpp"
#ifndef _WIN32
#include "app/PresentationTrace.hpp"
#endif
#include "app/ScrollDamage.hpp"
#include "app/Swapchain.hpp"
#include "app/VulkanCharts.hpp"
#include "app/VulkanUi.hpp"
#include <SDL3/SDL.h>
#include <cstdint>
#include <expected>
#include <imgui_impl_vulkan.h>
#include <memory>
#include <string_view>

namespace procglass {
class TimelineRenderer {
  public:
    TimelineRenderer() = default;
    ~TimelineRenderer();
    TimelineRenderer(const TimelineRenderer&) = delete;
    TimelineRenderer& operator=(const TimelineRenderer&) = delete;
    bool initialize(SDL_Window* window, bool traceFrames);
    std::expected<bool, std::string_view> beginFrame();
    bool beginMotion();
    ScrollDamage* scrollDamage() {
        return incrementalPresent_ && target_.transform == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? &damage_ : nullptr;
    }
    ChartLayer& layer() {
        return *layer_;
    }
    bool present(DisplayFrameClock* clock = nullptr);
    bool needsRebuild() const {
        return rebuild_;
    }
    ChartPainter& charts() {
        return charts_;
    }
    [[nodiscard]] std::uint64_t submittedFrames() const {
        return submittedFrames_;
    }

  private:
    bool chooseDevice();
    SDL_Window* window_{};
    VkInstance instance_{};
    VkPhysicalDevice physical_{};
    VkDevice device_{};
    VkQueue queue_{};
    uint32_t family_{};
    VkSurfaceKHR surface_{};
    VkSurfaceFormatKHR format_{};
    Swapchain target_;
    VulkanCharts charts_;
    CachedDrawing cached_;
    DrawPlan plan_;
    bool indirect_{};
    std::unique_ptr<ChartLayer> layer_;
    std::unique_ptr<VulkanUi> ui_;
    bool retainedFrame_{};
    ScrollDamage damage_;
    bool incrementalPresent_{}, previousScroll_{};
#ifndef _WIN32
    std::unique_ptr<PresentationTrace> presentationTrace_;
#endif
    bool sdlBackend_{};
    bool gpuBackend_{};
    bool rebuild_{}, relayout_{};
    std::uint64_t submittedFrames_{};
};
} // namespace procglass
