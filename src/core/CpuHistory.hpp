#pragma once

#include "core/IntervalRing.hpp"

#include <optional>

namespace procglass {

// Times are relative to one monotonic capture origin. Intervals are half-open.
struct CpuInterval {
    Milliseconds begin;
    Milliseconds end;
    double busyFraction;
    double capacityCores{};
};

struct CpuSummary {
    Milliseconds covered;
    std::optional<double> meanBusyFraction;
};

class CpuHistory {
  public:
    explicit CpuHistory(std::size_t capacity) : ring_(capacity) {}

    // Gaps are allowed. Invalid or overlapping input leaves existing history intact.
    [[nodiscard]] bool append(CpuInterval interval);
    void ensureCapacity(std::size_t capacity) {
        ring_.ensureCapacity(capacity);
    }
    void discardBefore(Milliseconds cutoff) {
        ring_.discardBefore(cutoff);
    }
    [[nodiscard]] CpuSummary summarize(Milliseconds begin, Milliseconds end) const;
    // Chronological, borrowed segments. Finish reading before the next append or move.
    [[nodiscard]] std::array<std::span<const CpuInterval>, 2> intervals() const {
        return ring_.intervals();
    }

  private:
    IntervalRing<CpuInterval> ring_;
};

} // namespace procglass
