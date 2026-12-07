#pragma once
#include "app/Appearance.hpp"
#include "app/ContributorView.hpp"
#include "app/HardwarePlot.hpp"
#include "app/IntervalInspector.hpp"
#include "app/SettingsDialog.hpp"
#include "app/WorkloadInspector.hpp"

namespace procglass {
class HardwareTimeline {
  public:
    void draw(const HardwareHistory& history, Milliseconds end, const DeviceNames& devices,
              const WorkloadHistory* workloads = nullptr);
    Appearance& appearance() {
        return appearance_;
    }
    [[nodiscard]] const Appearance& appearance() const {
        return appearance_;
    }
    [[nodiscard]] bool plotFocused() const {
        return plotFocused_;
    }
    [[nodiscard]] const SettingsDialog& settings() const {
        return settings_;
    }
    [[nodiscard]] bool animating() const {
        return view_.zooming();
    }
    void finishDrag() {
        restorePlotFocus_ = plotFocused_ && ImGui::GetIO().NavVisible;
        dragging_ = false;
        workloadInspector_.restoreSelection();
    }
    [[nodiscard]] const TimelineView& view() const {
        return view_;
    }
    [[nodiscard]] SubjectRef selectedLane() const {
        return contributors_.selectedLane();
    }
    [[nodiscard]] SubjectRef selectedMember() const {
        return contributors_.selectedMember();
    }
    [[nodiscard]] Resource focus() const {
        return focus_;
    }

  private:
    Appearance appearance_;
    SettingsDialog settings_;
    bool plotFocused_{}, restorePlotFocus_{};
    TimelineView view_;
    HardwarePlot plot_;
    IntervalInspector inspector_;
    WorkloadInspector workloadInspector_;
    Resource focus_{Resource::cpu};
    ContributorView contributors_;
    enum class Inspection { interval, contributors, observed };
    Inspection inspection_{Inspection::contributors};
    bool dragging_{};
    float dragX_{};
    Milliseconds cursor_{};
};
} // namespace procglass
