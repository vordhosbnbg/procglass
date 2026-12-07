#pragma once
#include <SDL3/SDL_events.h>
#include <memory>

namespace procglass {
class TitleBar;

// Keep the first press available for a double-click. Hand a drag to the compositor
// once the pointer moves, using its original Wayland input serial or an X11 WM request.
class WindowMove {
  public:
    explicit WindowMove(SDL_Window* window);
    ~WindowMove();
    bool available() const;
    bool handle(const SDL_Event& event, const TitleBar& bar, bool modal);

  private:
    struct WaylandInput;
    std::unique_ptr<WaylandInput> wayland_;
    SDL_Window* window_;
    bool x11_{}, pressed_{};
    SDL_FPoint start_{};
};
} // namespace procglass
