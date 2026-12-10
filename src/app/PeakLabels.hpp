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
struct PeakLabelCounts {
    unsigned chart{}, temperature{};
    bool operator==(const PeakLabelCounts&) const = default;
};
struct RankedPeakLabels {
    static constexpr unsigned limit = 2 * ChartPeaks::limit;
    std::array<ChartPeak, limit> peaks;
    unsigned count{};
    [[nodiscard]] std::span<const ChartPeak> entries() const {
        return std::span(peaks).first(count);
    }
};
inline RankedPeakLabels rankPeakLabels(std::span<const PeakSeries> series, PeakLabelCounts counts) {
    ChartPeaks chart, temperature;
    for (unsigned i = 0; i < series.size(); ++i) {
        const auto& s = series[i];
        const bool thermal = s.unit == Unit::celsius;
        if (!(thermal ? counts.temperature : counts.chart) || !(s.limit > 0) || !std::isfinite(s.limit))
            continue;
        auto& candidates = thermal ? temperature : chart;
        for (auto p : s.peaks.entries()) {
            p.series = i;
            p.score = p.value / s.limit;
            candidates.add(p);
        }
    }
    // Both groups share collision avoidance after each has selected its own candidates.
    RankedPeakLabels selected;
    auto next = std::ranges::copy(chart.entries(counts.chart), selected.peaks.begin()).out;
    next = std::ranges::copy(temperature.entries(counts.temperature), next).out;
    selected.count = static_cast<unsigned>(next - selected.peaks.begin());
    return selected;
}
class PeakLabelCache {
  public:
    void draw(ImDrawList& draw, ImFont& font, float em, TimeRange range, ImVec2 min, ImVec2 max,
              std::span<const PeakSeries> series, PeakLabelCounts counts, std::optional<float> cursor = {},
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
        std::array<Anchor, RankedPeakLabels::limit> anchors{};
        unsigned count{};
        bool operator==(const Layout&) const = default;
    };
    struct Box {
        ImVec2 min, max;
        bool moves{};
    };
    struct Placement {
        // A label can sit beside its marker, beside a previously placed box, or be hidden.
        static constexpr unsigned marker = RankedPeakLabels::limit, hidden = marker + 1;
        unsigned beside{hidden};
        bool left{};
        float top{};
    };
    using Boxes = std::array<Box, RankedPeakLabels::limit>;
    Boxes place(const Layout& layout, Milliseconds begin, std::optional<float> cursor,
                const std::array<float, RankedPeakLabels::limit>& x);
    Layout layout_;
    Milliseconds layoutBegin_{};
    std::optional<float> layoutCursor_;
    float clearance_{};
    std::array<Placement, RankedPeakLabels::limit> placements_{};
    const RankedPeakLabels& rank(std::span<const PeakSeries> series, PeakLabelCounts counts);
    Label& prepareLabel(unsigned slot, const PeakSeries& series, double value, ImFont& font, float em);
    std::array<Input, 4> inputs_{};
    std::size_t sourceCount_{};
    PeakLabelCounts rankedCounts_{};
    RankedPeakLabels ranked_;
    std::array<Label, RankedPeakLabels::limit> labels_{};
};
} // namespace procglass
