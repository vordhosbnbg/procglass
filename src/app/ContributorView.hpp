#pragma once
#include "app/WorkloadTrackView.hpp"
#include "core/WorkloadRanking.hpp"

namespace procglass {
class ContributorView {
  public:
    [[nodiscard]] std::optional<Milliseconds>
    draw(const WorkloadHistory& work, const HardwareHistory& hardware, Milliseconds latest, TimeRange selection,
         TimeRange viewport, Milliseconds cursor, Resource resource, bool dragging, std::optional<Milliseconds>& hover,
         const PlotPalette& colors, int peakLabels, int hoverContributors, ChartPainter* painter = nullptr,
         bool retain = false, std::size_t device = primaryIoDevice, TextMotion motion = TextMotion::fixed);
    void rankMemoryBy(MemoryMetric metric) {
        memoryMetric_ = metric;
    }
    WorkloadTrackView& tracks() {
        return details_;
    }
    std::optional<PlotHit> takePlotHit() {
        return details_.takePlotHit();
    }
    [[nodiscard]] bool expanded() const {
        return expanded_;
    }
    [[nodiscard]] SubjectRef expandedMember() const {
        return details_.expandedMember();
    }
    [[nodiscard]] bool detailOpen() const {
        return detailOpen_;
    }
    [[nodiscard]] SubjectRef selectedLane() const {
        return selected_;
    }
    [[nodiscard]] SubjectRef selectedMember() const {
        return details_.member();
    }

  private:
    WorkloadRanking ranking_, charges_;
    MemoryMetric memoryMetric_{};
    bool showAllDisks_{}, showAllInterfaces_{}, detailCharges_{}, rankByCycles_{};
    std::optional<TimeRange> rankedRange_;
    SubjectRef selected_;
    WorkloadTrackView details_;
    Resource detailResource_{};
    std::size_t detailDevice_{primaryIoDevice};
    bool detailOpen_{};
    bool expanded_{}, restoreRowFocus_{};
};
} // namespace procglass
