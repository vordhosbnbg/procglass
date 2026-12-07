#pragma once
#include "app/RecordedPeaks.hpp"
#include "core/WorkloadTracks.hpp"

namespace procglass {
class WorkloadPlot {
  public:
    PlotParts<WorkSpan> prepare(const IntervalRing<WorkSpan>& history, TimeRange range, bool markPeaks,
                                bool showResident);
    [[nodiscard]] double maximum(WorkMetric m) const {
        return maxima_[static_cast<unsigned>(m)];
    }
    [[nodiscard]] const ChartPeaks& peaks(WorkMetric m) const {
        return peaks_[static_cast<unsigned>(m)].labels();
    }

  private:
    using Values = std::array<double, static_cast<unsigned>(WorkMetric::count)>;
    void include(std::size_t begin, std::size_t end);
    std::vector<Values> tree_;
    std::array<RecordedPeaks, static_cast<unsigned>(WorkMetric::count)> peaks_;
    Values maxima_{};
    std::uint64_t source_{}, synced_{}, visibleFrom_{}, visibleTo_{};
};
} // namespace procglass
