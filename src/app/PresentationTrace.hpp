#pragma once
#include <array>
#include <cstdint>

struct SDL_Window;
struct wl_registry;
struct wl_surface;
struct wp_presentation;
struct wp_presentation_feedback;

namespace procglass {
// Optional Wayland diagnostics. Each feedback belongs to the next commit of the SDL window surface.
class PresentationTrace {
  public:
    explicit PresentationTrace(SDL_Window* window);
    ~PresentationTrace();
    PresentationTrace(const PresentationTrace&) = delete;
    PresentationTrace& operator=(const PresentationTrace&) = delete;
    void request(std::int64_t paintUs);
    void cancel(std::int64_t paintUs);

  private:
    struct Pending {
        wp_presentation_feedback* feedback{};
        std::int64_t paintUs{};
        void reset();
    };
    wl_registry* registry_{};
    wl_surface* surface_{};
    wp_presentation* presentation_{};
    std::array<Pending, 8> pending_{};
};
} // namespace procglass
