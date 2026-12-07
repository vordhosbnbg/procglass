#pragma once
#include "app/Appearance.hpp"
#include <SDL3/SDL_video.h>
#include <array>

namespace procglass {
enum class WindowAction { none, minimize, toggleMaximize, close };

class TitleBar {
  public:
    WindowAction draw(bool maximized, bool focused, const Appearance& appearance, double now);
    [[nodiscard]] bool moving() const {
        return hover_[0].moving() || hover_[1].moving() || hover_[2].moving();
    }
    [[nodiscard]] float height() const {
        return height_;
    }
    [[nodiscard]] SDL_HitTestResult hit(int x, int y, int width, int height, bool maximized) const;

  private:
    std::array<EasedValue, 3> hover_;
    float height_{34}, buttonWidth_{42}, edge_{5};
};
} // namespace procglass
