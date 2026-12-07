#pragma once
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"

#include <algorithm>
#include <cstring>

namespace procglass {
// The chart measures its columns once per layout. Only the digits are right-aligned;
// labels, units and the top of the plot never move in response to a reading.
class ChartReadouts {
  public:
    ChartReadouts(float width, int maxColumns)
        : width_(width), line_(ImGui::GetTextLineHeight()), gap_(ImGui::GetStyle().ItemInnerSpacing.x),
          labelWidth_(ImGui::CalcTextSize("Anon resident").x), numberWidth_(valueTextWidth("99999.999")),
          fieldWidth_(numberWidth_ + gap_ + valueTextWidth("MiB/s")), axisWidth_(valueTextWidth("0 – ") + fieldWidth_) {
        const auto minCell = labelWidth_ + gap_ + fieldWidth_;
        columns_ = std::clamp(int((width_ + line_) / (minCell + line_)), 1, maxColumns);
        stride_ = (width_ + line_) / columns_;
        stacked_ = width_ < minCell;
    }
    [[nodiscard]] int headingLines() const {
        return width_ < axisWidth_ + labelWidth_ + gap_ ? 2 : 1;
    }
    [[nodiscard]] int legendLines(int count) const {
        return ((count + columns_ - 1) / columns_) * (stacked_ ? 2 : 1);
    }
    void heading(ImVec2 pos, const char* text, const Label& maximum) const {
        const bool wrap = headingLines() == 2;
        const float axisX = wrap ? pos.x : pos.x + width_ - axisWidth_;
        const float axisY = wrap ? pos.y + line_ : pos.y;
        clipped(pos, wrap ? pos.x + width_ : axisX - gap_, ImGui::GetColorU32(ImGuiCol_Text), text);
        const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        ValueFont font;
        clipped({axisX, axisY}, pos.x + width_, muted, "0 –");
        reading({axisX + axisWidth_ - fieldWidth_, axisY}, pos.x + width_, maximum, muted);
    }
    void entry(ImVec2 origin, int index, const char* label, const Label& value, ImU32 color) const {
        const float left = origin.x + (index % columns_) * stride_;
        const float y = origin.y + (index / columns_) * (stacked_ ? 2 : 1) * line_;
        const float right = left + stride_ - line_;
        clipped({left, y}, stacked_ ? right : left + labelWidth_, color, label);
        ValueFont font;
        reading({stacked_ ? left : left + labelWidth_ + gap_, stacked_ ? y + line_ : y}, right, value, color);
    }

  private:
    void clipped(ImVec2 pos, float right, ImU32 color, const char* text, const char* end = nullptr) const {
        if (pos.x >= right)
            return;
        const ImVec4 clip{pos.x, pos.y, right, pos.y + line_};
        ImGui::GetWindowDrawList()->AddText(nullptr, 0, pos, color, text, end, 0, &clip);
    }
    void reading(ImVec2 pos, float right, const Label& value, ImU32 color) const {
        const char* text = value.data();
        const char* unit = std::strpbrk(text, " %");
        const auto digits = ImGui::CalcTextSize(text, unit).x;
        clipped({pos.x + std::max(0.f, numberWidth_ - digits), pos.y}, std::min(pos.x + numberWidth_, right), color,
                text, unit);
        if (unit)
            clipped({pos.x + numberWidth_ + gap_, pos.y}, right, color, *unit == ' ' ? unit + 1 : unit);
    }
    float width_, line_, gap_, labelWidth_, numberWidth_, fieldWidth_, axisWidth_, stride_;
    int columns_;
    bool stacked_;
};
} // namespace procglass
