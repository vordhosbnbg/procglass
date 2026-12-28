#pragma once
#include "app/TimelineView.hpp"
#include <imgui.h>

namespace procglass {
struct GridStyle {
    ImVec2 min, max;
    float metricBottom;
    ImU32 background, lines;
};

struct GridTicks {
    Milliseconds first, step, duration;
    unsigned count;
    explicit GridTicks(TimeRange range) : duration(range.end - range.begin) {
        step = timeGridSpacing(duration);
        first = range.begin / step * step;
        if (first < range.begin)
            first += step;
        count = first < range.end ? static_cast<unsigned>((range.end - first - Milliseconds{1}) / step + 1) : 0;
    }
};

inline float gridX(const GridStyle& style, Milliseconds offset, Milliseconds duration) {
    return style.min.x + (style.max.x - style.min.x) * offset.count() / duration.count();
}
inline void drawHorizontalGrid(ImDrawList& draw, const GridStyle& style) {
    for (float fraction : {.25f, .5f, .75f}) {
        const float y = style.min.y + (style.metricBottom - style.min.y) * fraction;
        draw.AddLine({style.min.x, y}, {style.max.x, y}, style.lines);
    }
}
inline void drawTimeGrid(ImDrawList& draw, const GridStyle& style, const GridTicks& ticks, Milliseconds begin) {
    auto offset = ticks.first - begin;
    for (unsigned i = 0; i < ticks.count; ++i, offset += ticks.step) {
        const float x = gridX(style, offset, ticks.duration);
        draw.AddLine({x, style.min.y}, {x, style.max.y}, style.lines);
    }
}
inline void drawChartGrid(ImDrawList& draw, const GridStyle& style, TimeRange range) {
    draw.AddRectFilled(style.min, style.max, style.background);
    drawHorizontalGrid(draw, style);
    drawTimeGrid(draw, style, GridTicks{range}, range.begin);
}
} // namespace procglass
