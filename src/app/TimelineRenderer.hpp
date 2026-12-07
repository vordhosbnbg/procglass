#pragma once

#include "app/Swapchain.hpp"
#include <SDL3/SDL.h>
#include <expected>
#include <imgui_impl_vulkan.h>
#include <string_view>

namespace procglass {
class TimelineRenderer {
  public:
    TimelineRenderer() = default;
    ~TimelineRenderer();
    TimelineRenderer(const TimelineRenderer&) = delete;
    TimelineRenderer& operator=(const TimelineRenderer&) = delete;
    bool initialize(SDL_Window* window);
    std::expected<bool, std::string_view> beginFrame();
    bool present();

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
    bool sdlBackend_{};
    bool gpuBackend_{};
    bool rebuild_{};
};
} // namespace procglass
