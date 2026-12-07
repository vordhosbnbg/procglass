#pragma once
#include "app/Appearance.hpp"
#include "app/ChartPainter.hpp"
#include "app/TimelineView.hpp"
#include "app/WorkloadPlot.hpp"
#include "core/WorkloadRanking.hpp"

namespace procglass {
void paintWorkloadSeries(ImDrawList& draw, ChartPainter* painter, const IntervalRing<WorkSpan>& history,
                         PlotParts<WorkSpan> visible, WorkMetric metric, TimeRange range, WorkloadStyle style);
struct PlotHit {
    double fraction;
    float width;
};
class WorkloadTrackView {
  public:
    [[nodiscard]] std::optional<PlotHit> takePlotHit();
    void open(SubjectRef lane);
    [[nodiscard]] std::optional<Milliseconds> draw(const WorkloadHistory& work, TimeRange viewport, TimeRange selection,
                                                   Milliseconds cursor, std::optional<Milliseconds>& hover,
                                                   const PlotPalette& colors, int peakLabels, int hoverContributors,
                                                   ChartPainter* painter = nullptr);
    [[nodiscard]] SubjectRef expandedMember() const {
        return expanded_;
    }
    [[nodiscard]] SubjectRef member() const {
        return member_;
    }

  private:
    void chooseMember(const WorkloadHistory& work);
    WorkloadTracks tracks_;
    WorkloadPlot plot_;
    HoverContributors hoverRanking_;
    SubjectRef lane_, member_, expanded_;
    ImVec2 plotMin_{}, plotMax_{};
    bool focusMember_{};
};
} // namespace procglass
