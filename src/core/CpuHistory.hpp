#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <optional>

namespace procglass {

using Milliseconds = std::chrono::milliseconds;

// Times are relative to one monotonic capture origin. Intervals are half-open.
struct CpuInterval {
    Milliseconds begin;
    Milliseconds end;
    double busyFraction;
};

struct CpuSummary {
    Milliseconds covered;
    std::optional<double> meanBusyFraction;
};

class CpuHistory {
  public:
    explicit CpuHistory(std::size_t capacity);

    // Gaps are allowed. Invalid or overlapping input leaves existing history intact.
    [[nodiscard]] bool append(CpuInterval interval);
    [[nodiscard]] CpuSummary summarize(Milliseconds begin, Milliseconds end) const;

  private:
    std::size_t capacity_;
    std::deque<CpuInterval> intervals_;
};

} // namespace procglass
