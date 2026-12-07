#pragma once
#include "app/Appearance.hpp"
#include "app/ChartPainter.hpp"
#include "app/HardwarePlot.hpp"
#include "app/TooltipText.hpp"

namespace procglass {
std::optional<unsigned> coreAt(const StackSpan& span, const CpuStackHistory& history, float height, float fromBottom);
void writeCpuStack(TooltipText& out, const StackSpan* span, const CpuStackHistory& history, std::optional<unsigned> hit,
                   const PlotPalette& colors, float opacity, Milliseconds time);
void inspectCpuStack(const StackSpan* span, const CpuStackHistory& history, ImVec2 origin, ImVec2 size,
                     const PlotPalette& colors, float opacity, Milliseconds time);
void drawCpuStack(ImDrawList& draw, ChartPainter* painter, const CpuStackPlot& plot, const CpuStackHistory& history,
                  TimeRange range, ImVec2 origin, ImVec2 size, const PlotPalette& colors, float opacity);
} // namespace procglass
