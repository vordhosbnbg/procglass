#pragma once
#include "app/HardwarePlot.hpp"

namespace procglass {
enum class Resource { cpu, memory, disk, network };
class HardwareTimeline {
  public:
    void draw(const HardwareHistory& history, Milliseconds end, const DeviceNames& devices);
    void finishDrag() {
        dragging_ = false;
    }
    [[nodiscard]] const TimelineView& view() const {
        return view_;
    }
    [[nodiscard]] Resource focus() const {
        return focus_;
    }

  private:
    TimelineView view_;
    HardwarePlot plot_;
    Resource focus_{Resource::cpu};
    bool dragging_{};
    Milliseconds cursor_{};
};
} // namespace procglass
