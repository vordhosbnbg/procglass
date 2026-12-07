#pragma once

#include "app/TimelineView.hpp"
#include <vector>

namespace procglass {
class CpuTimeline {
  public:
    void draw(const CpuHistory& history, Milliseconds end);
    void finishDrag() {
        dragging_ = false;
    }
    [[nodiscard]] const TimelineView& view() const {
        return view_;
    }

  private:
    struct Bar {
        float left, right, level;
    };
    void prepareBars(const CpuHistory& history, Milliseconds end, TimeRange range);
    TimelineView view_;
    std::vector<Bar> bars_;
    TimeRange cachedRange_{};
    Milliseconds cachedEnd_{-1};
    bool dragging_{};
    Milliseconds cursor_{};
};
} // namespace procglass
