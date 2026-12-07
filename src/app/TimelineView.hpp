#pragma once

#include "core/CpuHistory.hpp"

namespace procglass {
struct TimeRange {
    Milliseconds begin{};
    Milliseconds end{};
};

Milliseconds timeGridSpacing(Milliseconds duration);

class TimelineView {
  public:
    [[nodiscard]] TimeRange visibleRange(Milliseconds latest, Milliseconds oldest) const;
    [[nodiscard]] std::optional<TimeRange> selection() const;
    [[nodiscard]] bool following() const {
        return !right_;
    }
    [[nodiscard]] Milliseconds duration() const {
        return duration_;
    }
    void follow() {
        zoom_.reset();
        right_.reset();
    }
    void setDuration(Milliseconds duration);
    void zoomByWheel(double delta, double fraction, Milliseconds latest, Milliseconds oldest, double now, bool animate);
    bool advanceZoom(Milliseconds latest, Milliseconds oldest, double now, bool animate);
    [[nodiscard]] bool zooming() const {
        return zoom_.has_value();
    }
    void pan(Milliseconds by, Milliseconds latest, Milliseconds oldest);
    void pin(Milliseconds time, Milliseconds right);
    void extend(Milliseconds time);
    void clearSelection() {
        anchor_.reset();
    }

  private:
    struct Zoom {
        double start, target, time, anchor, fraction;
        bool allowStartupPadding;
        bool followEdge;
    };
    std::optional<Zoom> zoom_;
    Milliseconds duration_{std::chrono::seconds(30)};
    std::optional<Milliseconds> right_;
    std::optional<Milliseconds> anchor_;
    Milliseconds focus_{};
};
} // namespace procglass
