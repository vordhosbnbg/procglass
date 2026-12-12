#pragma once

#include "core/CpuHistory.hpp"
#include <variant>

namespace procglass {
struct TimeRange {
    Milliseconds begin{};
    Milliseconds end{};
};

Milliseconds timeGridSpacing(Milliseconds duration);

// Reveal the most recently recorded interval on the presentation clock.
class LiveEdge {
  public:
    Milliseconds advance(Milliseconds latest, Milliseconds period, double now, bool animate);
    [[nodiscard]] bool moving() const {
        return shown_ < target_;
    }

  private:
    Milliseconds start_{}, shown_{}, target_{-1}, travel_{};
    double since_{};
};

class TimelineView {
  public:
    [[nodiscard]] TimeRange visibleRange(Milliseconds latest, Milliseconds oldest) const;
    [[nodiscard]] std::optional<TimeRange> selection() const;
    [[nodiscard]] bool following() const {
        return !right_;
    }
    [[nodiscard]] bool targetingLive() const {
        return zoom_ ? zoom_->followEdge : following();
    }
    [[nodiscard]] Milliseconds duration() const {
        return duration_;
    }
    void follow() {
        zoom_.reset();
        right_.reset();
    }
    void pause(Milliseconds right) {
        zoom_.reset();
        right_ = right;
    }
    void easeNavigationFrom(TimeRange previous, Milliseconds latest, Milliseconds oldest, double now, bool animate);
    [[nodiscard]] Milliseconds targetDuration() const;
    void setDuration(Milliseconds duration);
    void zoomByWheel(double delta, double fraction, Milliseconds latest, Milliseconds oldest, double now, bool animate);
    bool advanceZoom(Milliseconds latest, Milliseconds oldest, double now, bool animate);
    [[nodiscard]] bool zooming() const {
        return zoom_.has_value();
    }
    void panFrom(Milliseconds origin, Milliseconds by, Milliseconds latest, Milliseconds oldest);
    void pan(Milliseconds by, Milliseconds latest, Milliseconds oldest, double now = 0, bool animate = false);
    void panByWheel(double delta, Milliseconds latest, Milliseconds oldest, double now, bool animate);
    void pin(Milliseconds time, Milliseconds right);
    void extend(Milliseconds time);
    void clearSelection() {
        anchor_.reset();
    }

  private:
    struct PointerAnchor {
        double captureTime, fraction;
        bool allowStartupPadding;
    };
    struct RightEdgeMotion {
        Milliseconds start, target;
    };
    struct Zoom {
        double start, target, time;
        bool followEdge;
        std::variant<PointerAnchor, RightEdgeMotion> placement;
    };
    std::optional<Zoom> zoom_;
    double zoomRemainder_{};
    double panRemainder_{};
    Milliseconds duration_{std::chrono::seconds(30)};
    std::optional<Milliseconds> right_;
    std::optional<Milliseconds> anchor_;
    Milliseconds focus_{};
};
} // namespace procglass
