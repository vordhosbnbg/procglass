#pragma once
#include "app/Appearance.hpp"
#include "app/ChartPainter.hpp"
#include "app/ChartReadouts.hpp"
#include "app/PeakLabels.hpp"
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
                                                   ChartPainter* painter = nullptr, bool retain = false,
                                                   bool showSwap = false, MemoryMetric memory = MemoryMetric::resident,
                                                   TextMotion motion = TextMotion::fixed);
    void releasePeakLabels() {
        peakLabels_ = {};
    }
    void resetLayout() {
        retained_ = hovered_ = false;
    }
    [[nodiscard]] bool retained() const {
        return retained_;
    }
    [[nodiscard]] bool hovered() const {
        return hovered_;
    }
    [[nodiscard]] ImVec4 hitBounds() const {
        return hitBounds_;
    }
    [[nodiscard]] std::optional<int> rowAt(ImVec2 point) const;
    [[nodiscard]] Milliseconds timeAt(TimeRange viewport, float x) const;
    [[nodiscard]] ContributorScope scope(unsigned row) const;
    [[nodiscard]] bool hasReading(unsigned row) const;
    bool refresh(TimeRange viewport, Milliseconds time, int peakLabels);
    [[nodiscard]] bool coverageFits() const;
    void drawNumbers(ImDrawList& draw) const;
    void drawPlots(ImDrawList& draw, ChartPainter& painter, TimeRange viewport, TimeRange selection,
                   Milliseconds cursor, std::optional<Milliseconds> hover, const PlotPalette& colors, int peakLabels,
                   int contributorRow, std::optional<TimeRange> contributorRange, TextMotion motion);
    [[nodiscard]] SubjectRef expandedMember() const {
        return expanded_;
    }
    [[nodiscard]] SubjectRef member() const {
        return member_;
    }

  private:
    struct Row {
        float top{}, bottom{};
        double limit{1.};
        ValueField summary, maximum, first, second;
        ImVec4 sourceHint{};
    };
    void paintRow(ImDrawList& draw, ChartPainter* painter, unsigned index, PlotParts<WorkSpan> visible,
                  TimeRange viewport, TimeRange selection, Milliseconds cursor, std::optional<Milliseconds> hover,
                  const PlotPalette& colors, int peakLabels, bool retained, std::optional<TimeRange> contributorRange,
                  TextMotion motion);
    void chooseMember(const WorkloadHistory& work);
    WorkloadTracks tracks_;
    WorkloadPlot plot_;
    HoverContributors hoverRanking_;
    SubjectRef lane_, member_, expanded_;
    ImVec2 plotMin_{}, plotMax_{};
    std::array<Row, 3> rows_{};
    std::array<PeakLabelCache, 3> peakLabels_;
    unsigned rowCount_{};
    TimeRange preparedRange_{};
    WorkSpan sample_{};
    ImVec2 footer_{}, coveragePos_{};
    ImVec4 hitBounds_{};
    ImFont* face_{};
    ImU32 muted_{};
    float line_{};
    bool focusMember_{}, retained_{}, hovered_{}, coverageLine_{};
    bool windows_{}, showSwap_{};
    MemoryMetric memoryMetric_{};
};
} // namespace procglass
