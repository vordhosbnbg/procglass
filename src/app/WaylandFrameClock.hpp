#pragma once
#include <utility>
struct SDL_Window;
struct wl_surface;
struct wl_callback;

namespace procglass {
// The next successful surface commit owns this one-shot request. The listener only
// sets a flag. SDL may dispatch it inside a platform call, including an event drain.
class WaylandFrameClock {
  public:
    WaylandFrameClock() = default;
    WaylandFrameClock(const WaylandFrameClock&) = delete;
    WaylandFrameClock& operator=(const WaylandFrameClock&) = delete;
    ~WaylandFrameClock();
    void attach(SDL_Window* window);
    void request();
    void cancel();
    bool native() const {
        return surface_ != nullptr;
    }
    bool waiting() const {
        return callback_ != nullptr;
    }
    bool takeReady() {
        return std::exchange(ready_, false);
    }

  private:
    wl_surface* surface_{};
    wl_callback* callback_{};
    bool ready_{};
};
} // namespace procglass
