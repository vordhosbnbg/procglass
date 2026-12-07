#pragma once
#include "app/HardwarePlot.hpp"
#include <imgui.h>

namespace procglass {
void drawStaircase(ImDrawList& draw, PlotParts<PlotSpan> spans, TimeRange range, ImVec2 origin, ImVec2 size,
                   double limit, ImU32 stroke, ImU32 fill);
}
