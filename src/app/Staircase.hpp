#pragma once
#include "app/HardwarePlot.hpp"
#include <imgui.h>

namespace procglass {
void drawStaircase(ImDrawList& draw, const ChartView& spans, TimeRange range, ImVec2 origin, ImVec2 size, double limit,
                   ImU32 stroke, ImU32 fill, float thickness = 1.3f);

} // namespace procglass
