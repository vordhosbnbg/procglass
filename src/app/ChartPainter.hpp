#pragma once
#include "app/ChartGrid.hpp"
#include "app/ChartOverlay.hpp"
#include "app/ChartSpans.hpp"
#include "app/TimelineView.hpp"
#include <imgui.h>

namespace procglass {
struct ChartStyle {
    ImVec2 origin, size;
    double limit;
    ImU32 stroke, fill;
    bool dashed{};
};
struct WorkSpan;
enum class WorkMetric : unsigned;
struct WorkloadStyle {
    ImVec2 origin;
    float width, bottom;
    double limit;
    ImU32 stroke, fill, partial;
};
class CpuStackPlot;
class CpuStackHistory;
struct StackStyle {
    ImVec2 origin, size;
    float density;
    std::array<ImU32, 4> palette;
};
class ChartPainter {
  public:
    virtual ~ChartPainter() = default;
    // The visible readings and chart resolution are identical to the specified preceding pose.
    virtual void reuseHardwareRange(std::optional<TimeRange>) {}
    virtual ChartOverlay* overlay() {
        return nullptr;
    }
    virtual bool queueGrid(unsigned, ImDrawList&, const GridStyle&, TimeRange) {
        return false;
    }
    virtual bool queueWorkload(const IntervalRing<WorkSpan>&, PlotParts<WorkSpan>, WorkMetric, TimeRange, WorkloadStyle,
                               ImDrawList&) {
        return false;
    }
    virtual bool queueStack(const CpuStackPlot&, const CpuStackHistory&, TimeRange, StackStyle, ImDrawList&) {
        return false;
    }
    virtual bool queue(unsigned slot, ChartSpans& captured, ChartView visible, TimeRange range, ChartStyle style,
                       ImDrawList& list) = 0;
};
} // namespace procglass
