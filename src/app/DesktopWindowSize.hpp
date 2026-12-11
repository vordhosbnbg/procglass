#pragma once
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>

namespace procglass {
class DesktopWindowSize {
  public:
    static constexpr SDL_Point initial{900, 600};
#ifdef _WIN32
    // SDL's Windows window coordinates are physical pixels. Preserve the logical
    // client size across a DPI change, including any resize made by the user.
    static SDL_Point scaled(SDL_Point pixels, float before, float after, SDL_Rect usable) {
        const auto scale = [](float value) { return std::isfinite(value) && value > 0.f ? value : 1.f; };
        const auto ratio = static_cast<double>(scale(after)) / scale(before);
        const auto extent = [ratio](int size, int limit) {
            return std::clamp(static_cast<int>(std::lround(size * ratio)), 1, limit > 0 ? limit : SDL_MAX_SINT32);
        };
        return {extent(pixels.x, usable.w), extent(pixels.y, usable.h)};
    }
    SDL_Point first() {
        const auto display = SDL_GetPrimaryDisplay();
        const auto scale = SDL_GetDisplayContentScale(display);
        scale_ = scale > 0.f ? scale : 1.f;
        return scaled(initial, 1.f, scale_, usableBounds(display));
    }
    void refresh(SDL_Window* window, float scale) {
        if (!(scale > 0.f) || scale == scale_ ||
            (SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)))
            return;
        SDL_Point current{};
        if (!SDL_GetWindowSize(window, &current.x, &current.y))
            return;
        const auto next = scaled(current, scale_, scale, usableBounds(SDL_GetDisplayForWindow(window)));
        if ((next.x == current.x && next.y == current.y) || SDL_SetWindowSize(window, next.x, next.y))
            scale_ = scale;
    }

  private:
    static SDL_Rect usableBounds(SDL_DisplayID display) {
        SDL_Rect bounds{};
        if (!SDL_GetDisplayUsableBounds(display, &bounds))
            return {};
        return bounds;
    }
    float scale_{1.f};
#else
    SDL_Point first() const {
        return initial;
    }
    void refresh(SDL_Window*, float) {}
#endif
};
} // namespace procglass
