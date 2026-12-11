#pragma once
#include "app/Appearance.hpp"
#include "app/DesktopPreferences.hpp"
#include "collect/linux/WorkloadCaptureStatus.hpp"
#include "core/SamplingInterval.hpp"
#include <optional>
#include <utility>

namespace procglass {
class SettingsDialog {
  public:
    DesktopPreferences preferences;
    bool takePreferencesChanged() {
        return std::exchange(preferencesChanged_, false);
    }
    static float buttonSize();
    void draw(ImVec2 buttonPosition, Appearance& appearance, double now, WorkloadCaptureStatus capture);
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
    [[nodiscard]] bool captureChanged(WorkloadCaptureStatus capture) const {
        return capture != capture_;
    }
    [[nodiscard]] bool buttonFocused() const {
        return buttonFocused_;
    }

  private:
    struct ScaleDrag {
        ImGuiID id;
        ImVec2 windowPos, windowSize, trackPos;
        float trackWidth, grabSize;
    };
    std::optional<ScaleDrag> scaleDrag_;
    WorkloadCaptureStatus capture_;
    SamplingInterval samplingInterval_;
    EasedValue opacity_, gearHighlight_;
    bool stackCpuByCore_{}, closing_{}, preferencesChanged_{};
    bool open_{}, returnFocus_{}, buttonFocused_{};
};
} // namespace procglass
