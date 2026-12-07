#pragma once
#include "app/Appearance.hpp"
#include "app/ChartPainter.hpp"
#include "app/HardwarePlot.hpp"

namespace procglass {
void inspectCpuStack(const StackSpan* span, const CpuStackHistory& history, ImVec2 origin, ImVec2 size,
                     const PlotPalette& colors, float opacity, Milliseconds time);
void drawCpuStack(ImDrawList& draw, ChartPainter* painter, const CpuStackPlot& plot, const CpuStackHistory& history,
                  TimeRange range, ImVec2 origin, ImVec2 size, const PlotPalette& colors, float opacity);
} // namespace procglass
