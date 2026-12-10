#pragma once
#include "app/ChartOverlay.hpp"
#include "app/ChartPeaks.hpp"
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"
#include <string_view>

namespace procglass {
struct PeakSeries {
    const ChartPeaks& peaks;
    const char* label;
    Unit unit;
    double limit;
    ImU32 color;
    float top, bottom;
};
inline ChartPeaks rankPeakLabels(std::span<const PeakSeries> series, unsigned count) {
    ChartPeaks ranked;
    std::optional<ChartPeak> hottest;
    for (unsigned i = 0; i < series.size(); ++i) {
        const auto& s = series[i];
        if (!(s.limit > 0) || !std::isfinite(s.limit))
            continue;
        for (auto p : s.peaks.entries()) {
            p.series = i;
            p.score = p.value / s.limit;
            ranked.add(p);
            if (s.unit == Unit::celsius && (!hottest || p.score > hottest->score))
                hottest = p;
        }
    }
    if (count < 2 || !hottest ||
        std::ranges::any_of(
            ranked.entries(count), [&](const ChartPeak& peak) { return series[peak.series].unit == Unit::celsius; }))
        return ranked;
    // Keep room for a thermal peak when the user has asked for multiple labels.
    ChartPeaks withTemperature;
    for (const auto& peak : ranked.entries(count - 1))
        withTemperature.add(peak);
    withTemperature.add(*hottest);
    return withTemperature;
}
// Series share the chart’s budget of up to three displayed labels.
class PeakLabelCache {
  public:
    void draw(ImDrawList& draw, ImFont& font, float em, TimeRange range, ImVec2 min, ImVec2 max,
              std::span<const PeakSeries> series, unsigned count, std::optional<float> cursor = {},
              ChartOverlay* overlay = nullptr);

  private:
    struct Input {
        ChartPeaks peaks;
        double scale{};
    };
    struct Label {
        std::string_view prefix;
        Unit unit{};
        double value{};
        std::array<char, 96> text{};
        ChartGlyphs glyphs;
        ImFont* font{};
        float em{}, density{}, width{};
    };
    struct Anchor {
        Milliseconds time{};
        float y{}, width{};
        bool operator==(const Anchor&) const = default;
    };
    struct Layout {
        float left{}, top{}, right{}, bottom{}, em{};
        Milliseconds span{};
        std::array<Anchor, ChartPeaks::limit> anchors{};
        unsigned count{};
        bool operator==(const Layout&) const = default;
    };
    struct Box {
        ImVec2 min, max;
        bool moves{};
    };
    struct Placement {
        // A label can sit beside its marker, beside a previously placed box, or be hidden.
        static constexpr unsigned marker = ChartPeaks::limit, hidden = marker + 1;
        unsigned beside{hidden};
        bool left{};
        float top{};
    };
    using Boxes = std::array<Box, ChartPeaks::limit>;
    Boxes place(const Layout& layout, Milliseconds begin, std::optional<float> cursor,
                const std::array<float, ChartPeaks::limit>& x);
    Layout layout_;
    Milliseconds layoutBegin_{};
    std::optional<float> layoutCursor_;
    float clearance_{};
    std::array<Placement, ChartPeaks::limit> placements_{};
    const ChartPeaks& rank(std::span<const PeakSeries> series, unsigned count);
    Label& prepareLabel(unsigned slot, const PeakSeries& series, double value, ImFont& font, float em);
    std::array<Input, 4> inputs_{};
    std::size_t sourceCount_{};
    unsigned rankedCount_{};
    ChartPeaks ranked_;
    std::array<Label, ChartPeaks::limit> labels_{};
};
} // namespace procglass
