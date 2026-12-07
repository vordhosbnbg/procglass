#pragma once

#include "core/CpuHistory.hpp"

namespace procglass {
struct TimeRange {
    Milliseconds begin{};
    Milliseconds end{};
};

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
        right_.reset();
    }
    void setDuration(Milliseconds duration);
    void pan(Milliseconds by, Milliseconds latest, Milliseconds oldest);
    void pin(Milliseconds time, Milliseconds right);
    void extend(Milliseconds time);
    void clearSelection() {
        anchor_.reset();
    }

  private:
    Milliseconds duration_{std::chrono::seconds(30)};
    std::optional<Milliseconds> right_;
    std::optional<Milliseconds> anchor_;
    Milliseconds focus_{};
};
} // namespace procglass
