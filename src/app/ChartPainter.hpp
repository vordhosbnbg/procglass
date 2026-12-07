#pragma once
#include "app/ChartSpans.hpp"
#include "app/TimelineView.hpp"
#include <imgui.h>

namespace procglass {
struct ChartStyle {
    ImVec2 origin, size;
    double limit;
    ImU32 stroke, fill;
};
class ChartPainter {
  public:
    virtual ~ChartPainter() = default;
    virtual bool queue(unsigned slot, ChartSpans& captured, ChartSpans& visible, TimeRange range, ChartStyle style,
                       ImDrawList& list) = 0;
};
} // namespace procglass
