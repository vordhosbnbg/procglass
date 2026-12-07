#pragma once
#include "app/Appearance.hpp"
#include "app/HardwarePlot.hpp"

namespace procglass {
void drawCpuStack(const CpuStackPlot& plot, const CpuStackHistory& history, TimeRange range, ImVec2 origin, ImVec2 size,
                  const PlotPalette& colors, float opacity, std::optional<Milliseconds> hover);
} // namespace procglass
