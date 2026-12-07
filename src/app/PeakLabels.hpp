#pragma once
#include "app/ChartPeaks.hpp"
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"
#include <cstdio>

namespace procglass {
struct PeakSeries {
    const ChartPeaks& peaks;
    const char* label;
    Unit unit;
    double limit;
    ImU32 color;
    float top, bottom;
};
inline ChartPeaks rankPeakLabels(std::span<const PeakSeries> series) {
    ChartPeaks ranked;
    for (unsigned i = 0; i < series.size(); ++i) {
        const auto& s = series[i];
        if (!(s.limit > 0) || !std::isfinite(s.limit))
            continue;
        for (auto p : s.peaks.entries()) {
            p.series = i;
            p.score = p.value / s.limit;
            ranked.add(p);
        }
    }
    return ranked;
}
inline void drawPeakLabels(ImDrawList& draw, ImFont& font, float em, TimeRange range, ImVec2 min, ImVec2 max,
                           std::span<const PeakSeries> series, unsigned count, std::optional<float> cursor = {}) {
    if (!count || max.x <= min.x || max.y <= min.y)
        return;
    const auto ranked = rankPeakLabels(series);
    const float pad = std::max(2.f, em * .15f), gap = std::max(3.f, em * .28f);
    struct Box {
        ImVec2 a, b;
    };
    std::array<Box, ChartPeaks::limit> placed{};
    unsigned used{};
    const auto background = ImGui::GetColorU32(ImGuiCol_PopupBg) | IM_COL32_A_MASK;
    for (const auto& peak : ranked.entries(count)) {
        const auto& s = series[peak.series];
        const float x =
            min.x + (max.x - min.x) * double((peak.time - range.begin).count()) / (range.end - range.begin).count();
        const float y = s.bottom - 1 - std::clamp(peak.score, 0., 1.) * (s.bottom - s.top - 1);
        const auto number = formatValue(peak.value, s.unit);
        char text[96];
        std::snprintf(text, sizeof text, "%s %s", s.label, number.data());
        const float w = std::trunc(font.CalcTextSizeA(em, FLT_MAX, 0, text).x + .99999f) + 2 * pad, h = em + 2 * pad;
        if (w > max.x - min.x || h > max.y - min.y)
            continue;
        auto place = [&](float left, float top) {
            left = std::clamp(left, min.x, max.x - w);
            top = std::clamp(top, min.y, max.y - h);
            Box box{{left, top}, {left + w, top + h}};
            if (cursor && *cursor > left - gap && *cursor < box.b.x + gap)
                return false;
            for (unsigned i = 0; i < used; ++i) {
                const auto& other = placed[i];
                if (box.a.x < other.b.x + pad && other.a.x < box.b.x + pad && box.a.y < other.b.y + pad &&
                    other.a.y < box.b.y + pad)
                    return false;
            }
            placed[used++] = box;
            return true;
        };
        bool fits = false;
        for (auto top : {y - h - gap, y + gap, min.y, max.y - h}) {
            if (place(x + gap, top) || place(x - w - gap, top)) {
                fits = true;
                break;
            }
            // Clustered peaks sometimes share a pixel. Try either side of an earlier label.
            for (unsigned i = 0; i < used; ++i)
                if (place(placed[i].b.x + 2 * pad, top) || place(placed[i].a.x - w - 2 * pad, top)) {
                    fits = true;
                    break;
                }
            if (fits)
                break;
        }
        if (!fits)
            continue;
        const auto& box = placed[used - 1];
        draw.AddLine({x, y}, {std::clamp(x, box.a.x, box.b.x), std::clamp(y, box.a.y, box.b.y)}, s.color);
        draw.AddCircleFilled({x, y}, pad, s.color, 8);
        draw.AddRectFilled(box.a, box.b, background, pad);
        draw.AddText(&font, em, {box.a.x + pad, box.a.y + pad}, ImGui::GetColorU32(ImGuiCol_Text), text);
    }
}
} // namespace procglass
