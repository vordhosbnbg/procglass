#pragma once
#include "app/MetricFormat.hpp"
#include "app/TimelineView.hpp"
#include "app/Typography.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace procglass {
struct ValueField {
    ImFont* font{};
    ImVec2 pos{};
    float size{}, right{}, digitsWidth{}, gap{};
    ImU32 color{};
    void draw(ImDrawList& list, const Label& value) const {
        const char* text = value.data();
        const char* unit = std::strpbrk(text, " %");
        const auto digits = std::trunc(font->CalcTextSizeA(size, FLT_MAX, 0, text, unit).x + .99999f);
        const auto part = [&](float x, float endX, const char* first, const char* last) {
            if (x >= endX)
                return;
            const ImVec4 clip{x, pos.y, endX, pos.y + size};
            list.AddText(font, size, {x, pos.y}, color, first, last, 0, &clip);
        };
        part(pos.x + std::max(0.f, digitsWidth - digits), std::min(pos.x + digitsWidth, right), text, unit);
        if (unit)
            part(pos.x + digitsWidth + gap, right, *unit == ' ' ? unit + 1 : unit, nullptr);
    }
};
// Both timelines use the same plot bounds for painting and input. Labels and units
// keep their anchors when readings change or a series has a gap.
class ChartReadouts {
  public:
    ChartReadouts(float width, int maxColumns)
        : width_(width), line_(ImGui::GetTextLineHeight()), gap_(ImGui::GetStyle().ItemInnerSpacing.x),
          labelWidth_(ImGui::CalcTextSize("Anon resident").x), numberWidth_(valueTextWidth("99999.999")),
          fieldWidth_(numberWidth_ + gap_ + valueTextWidth("MiB/s")), axisWidth_(valueTextWidth("0 – ") + fieldWidth_) {
        const auto minCell = labelWidth_ + gap_ + fieldWidth_;
        identityWidth_ = std::max(9.f * line_, 1.15f * fieldWidth_);
        legendWidth_ = minCell + line_;
        wide_ = width_ >= identityWidth_ + legendWidth_ + 22.f * line_;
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
    [[nodiscard]] bool wide() const {
        return wide_;
    }
    [[nodiscard]] float plotLeft() const {
        return wide_ ? identityWidth_ + line_ : 0.f;
    }
    [[nodiscard]] float plotWidth() const {
        return wide_ ? width_ - plotLeft() - line_ - legendWidth_ : width_;
    }
    [[nodiscard]] float plotTop(int entries) const {
        return wide_ ? line_ * .5f : (headingLines() + legendLines(entries)) * line_ + 2;
    }
    [[nodiscard]] float minimumHeight(int entries, float compactPlotLines) const {
        return wide_ ? 5.7f * line_ : plotTop(entries) + compactPlotLines * line_;
    }
    // A retained compact row also records where a clipped device name needs a native tooltip.
    ImVec4 heading(ImVec2 pos, const char* title, const char* source, const Label& current, const Label& maximum,
                   ValueField* summary = nullptr, ValueField* axis = nullptr) const {
        const auto ink = ImGui::GetColorU32(ImGuiCol_Text), muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        if (wide_) {
            const float right = pos.x + identityWidth_;
            const float top = pos.y + .5f * line_;
            clipped({pos.x, top}, right, ink, title);
            const ImVec4 sourceClip{pos.x, top + 1.2f * line_, right, top + 3.2f * line_};
            ImGui::GetWindowDrawList()->AddText(nullptr, 0, {pos.x, sourceClip.y}, muted, source, nullptr,
                                                identityWidth_, &sourceClip);
            if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({pos.x, sourceClip.y}, {right, sourceClip.w}) &&
                ImGui::CalcTextSize(source, nullptr, false, identityWidth_).y > 2 * line_)
                ImGui::SetTooltip("%s", source);
            {
                ValueFont values;
                ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.12f);
                reading({pos.x, top + 3.25f * line_}, right, current, ink, summary, numberWidth_ * 1.12f);
                ImGui::PopFont();
            }
            entry(pos, 3, "Scale max", maximum, muted, false, axis);
            return {};
        }
        char text[384];
        std::snprintf(text, sizeof text, "%s   %s", title, source);
        const bool wrap = headingLines() == 2;
        const float axisX = wrap ? pos.x : pos.x + width_ - axisWidth_;
        const float axisY = wrap ? pos.y + line_ : pos.y;
        const float right = wrap ? pos.x + width_ : axisX - gap_;
        clipped(pos, right, ink, text);
        const bool overSource = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(pos, {right, pos.y + line_});
        ImVec4 sourceHint{};
        if ((summary || overSource) && ImGui::CalcTextSize(text).x > right - pos.x) {
            sourceHint = {pos.x, pos.y, right, pos.y + line_};
            if (overSource)
                ImGui::SetTooltip("%s", text);
        }
        ValueFont font;
        clipped({axisX, axisY}, pos.x + width_, muted, "0 –");
        reading({axisX + axisWidth_ - fieldWidth_, axisY}, pos.x + width_, maximum, muted, axis);
        return sourceHint;
    }
    void entry(ImVec2 origin, int index, const char* labelText, const Label& value, ImU32 color, bool series = true,
               ValueField* field = nullptr) const {
        if (wide_) {
            const float left = origin.x + width_ - legendWidth_, right = origin.x + width_;
            const float y = origin.y + (.5f + 1.18f * index) * line_;
            const float label = left + line_;
            if (series)
                ImGui::GetWindowDrawList()->AddRectFilled({left, y + .36f * line_},
                                                          {left + .58f * line_, y + .66f * line_}, color);
            clipped({label, y}, label + labelWidth_, ImGui::GetColorU32(ImGuiCol_TextDisabled), labelText);
            ValueFont font;
            reading({label + labelWidth_ + gap_, y}, right, value, series ? ImGui::GetColorU32(ImGuiCol_Text) : color,
                    field);
            return;
        }
        const float left = origin.x + (index % columns_) * stride_;
        const float y = origin.y + (index / columns_) * (stacked_ ? 2 : 1) * line_;
        const float right = left + stride_ - line_;
        clipped({left, y}, stacked_ ? right : left + labelWidth_, color, labelText);
        ValueFont font;
        reading({stacked_ ? left : left + labelWidth_ + gap_, stacked_ ? y + line_ : y}, right, value, color, field);
    }

  private:
    void clipped(ImVec2 pos, float right, ImU32 color, const char* text, const char* end = nullptr) const {
        if (pos.x >= right)
            return;
        const ImVec4 clip{pos.x, pos.y, right, pos.y + ImGui::GetTextLineHeight()};
        ImGui::GetWindowDrawList()->AddText(nullptr, 0, pos, color, text, end, 0, &clip);
    }
    void reading(ImVec2 pos, float right, const Label& value, ImU32 color, ValueField* retained,
                 float digitsWidth = 0.f) const {
        ValueField field{
            ImGui::GetFont(), pos, ImGui::GetFontSize(), right, digitsWidth ? digitsWidth : numberWidth_, gap_, color};
        if (retained)
            *retained = field;
        else
            field.draw(*ImGui::GetWindowDrawList(), value);
    }
    float width_, line_, gap_, labelWidth_, numberWidth_, fieldWidth_, axisWidth_, stride_;
    float identityWidth_, legendWidth_;
    int columns_;
    bool stacked_, wide_;
};
inline void drawChartGrid(ImDrawList& draw, ImVec2 min, ImVec2 max, float metricBottom, TimeRange range,
                          ImU32 background, ImU32 grid) {
    draw.AddRectFilled(min, max, background);
    for (float fraction : {.25f, .5f, .75f}) {
        const float y = min.y + (metricBottom - min.y) * fraction;
        draw.AddLine({min.x, y}, {max.x, y}, grid);
    }
    const auto duration = range.end - range.begin, step = timeGridSpacing(duration);
    for (auto tick = range.begin / step * step; tick < range.end; tick += step) {
        if (tick >= range.begin) {
            const float x = min.x + (max.x - min.x) * (tick - range.begin).count() / duration.count();
            draw.AddLine({x, min.y}, {x, max.y}, grid);
        }
    }
}
} // namespace procglass
