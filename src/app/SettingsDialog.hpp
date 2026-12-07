#pragma once
#include "app/Appearance.hpp"

namespace procglass {
class SettingsDialog {
  public:
    void draw(ImVec2 buttonPosition, Appearance& appearance, double now);
    [[nodiscard]] bool moving() const {
        return opacity_.moving() || gearHighlight_.moving();
    }
    [[nodiscard]] bool needsFocus() const {
        return returnFocus_;
    }
    [[nodiscard]] double opacity() const {
        return opacity_.value();
    }
    [[nodiscard]] bool open() const {
        return open_;
    }
    [[nodiscard]] bool buttonFocused() const {
        return buttonFocused_;
    }

  private:
    EasedValue opacity_, gearHighlight_;
    bool closing_{};
    bool open_{}, returnFocus_{}, buttonFocused_{};
};
} // namespace procglass
