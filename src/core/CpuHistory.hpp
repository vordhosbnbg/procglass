#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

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
    void discardBefore(Milliseconds cutoff);
    [[nodiscard]] CpuSummary summarize(Milliseconds begin, Milliseconds end) const;
    // Chronological, borrowed segments. Finish reading before the next append or move.
    [[nodiscard]] std::array<std::span<const CpuInterval>, 2> intervals() const;

  private:
    std::vector<CpuInterval> slots_;
    std::size_t first_{};
    std::size_t count_{};
};

} // namespace procglass
