#pragma once
#include "app/Appearance.hpp"
#include "core/SamplingInterval.hpp"

namespace procglass {
class SettingsDialog {
  public:
    void draw(ImVec2 buttonPosition, Appearance& appearance, double now);
    [[nodiscard]] SamplingInterval samplingInterval() const {
        return samplingInterval_;
    }
    [[nodiscard]] bool stackCpuByCore() const {
        return stackCpuByCore_;
    }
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
    SamplingInterval samplingInterval_;
    EasedValue opacity_, gearHighlight_;
    bool stackCpuByCore_{}, closing_{};
    bool open_{}, returnFocus_{}, buttonFocused_{};
};
} // namespace procglass
