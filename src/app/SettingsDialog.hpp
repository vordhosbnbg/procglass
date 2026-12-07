#pragma once
#include "app/Appearance.hpp"

namespace procglass {
class SettingsDialog {
  public:
    void draw(ImVec2 buttonPosition, Appearance& appearance);
    [[nodiscard]] bool open() const {
        return open_;
    }
    [[nodiscard]] bool buttonFocused() const {
        return buttonFocused_;
    }

  private:
    bool open_{}, returnFocus_{}, buttonFocused_{};
};
} // namespace procglass
