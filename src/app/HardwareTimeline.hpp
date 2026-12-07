#pragma once
#include "app/ContributorView.hpp"
#include "app/HardwarePlot.hpp"
#include "app/IntervalInspector.hpp"
#include "app/WorkloadInspector.hpp"

namespace procglass {
class HardwareTimeline {
  public:
    void draw(const HardwareHistory& history, Milliseconds end, const DeviceNames& devices,
              const WorkloadHistory* workloads = nullptr);
    void finishDrag() {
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
