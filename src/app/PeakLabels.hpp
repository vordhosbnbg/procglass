#pragma once
#include "app/ChartGlyphs.hpp"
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
// A chart has up to three sources (primary, secondary and pressure) and three displayed labels.
class PeakLabelCache {
  public:
    void draw(ImDrawList& draw, ImFont& font, float em, TimeRange range, ImVec2 min, ImVec2 max,
              std::span<const PeakSeries> series, unsigned count, std::optional<float> cursor = {});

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
    const ChartPeaks& rank(std::span<const PeakSeries> series);
    Label& prepareLabel(unsigned slot, const PeakSeries& series, double value, ImFont& font, float em);
    std::array<Input, 3> inputs_{};
    std::size_t sourceCount_{};
    ChartPeaks ranked_;
    std::array<Label, ChartPeaks::limit> labels_{};
};
} // namespace procglass
