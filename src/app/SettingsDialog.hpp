#pragma once
#include "app/Appearance.hpp"
#include "app/DesktopPreferences.hpp"
#include "collect/WorkloadCaptureStatus.hpp"
#include "core/SamplingInterval.hpp"
#include <optional>
#include <utility>

namespace procglass {
class SettingsDialog {
  public:
    DesktopPreferences preferences;
    bool nvidiaActive{};
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    bool adaReplay{};
#endif
    bool takePreferencesChanged() {
        return std::exchange(preferencesChanged_, false);
    }
#ifdef PROCGLASS_WINDOWS_SAMPLER
    bool takeNvidiaElevationRequest() {
        return std::exchange(elevateSampler_, false);
    }
    windows::NvidiaTaskAction takeNvidiaTaskAction() {
        return std::exchange(taskAction_, windows::NvidiaTaskAction::none);
    }
#endif
    void draw(float buttonSize, Appearance& appearance, double now, WorkloadCaptureStatus capture);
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
#ifdef PROCGLASS_WINDOWS_SAMPLER
    bool elevateSampler_{};
    windows::NvidiaTaskAction taskAction_{};
#endif
    SamplingInterval samplingInterval_;
    EasedValue opacity_, gearHighlight_;
    bool stackCpuByCore_{}, closing_{}, preferencesChanged_{};
    bool open_{}, returnFocus_{}, buttonFocused_{};
};
} // namespace procglass
