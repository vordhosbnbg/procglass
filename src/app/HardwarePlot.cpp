#include "app/HardwarePlot.hpp"

#include <cmath>

namespace procglass {
void HardwarePlot::prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels) {
    pixels = std::clamp(pixels, 1, 2048);
    if (range.begin == range_.begin && range.end == range_.end && latest == latest_ && pixels == columns())
        return;
    range_ = range;
    latest_ = latest;
    columns_.assign(pixels, HardwareValues{});
    peaks_ = {};
    const auto duration = (range.end - range.begin).count();
    const auto parts = history.intervals();
    for (auto part : parts) {
        for (const auto& item : part) {
            const auto left = std::max(item.begin, range.begin), right = std::min(item.end, range.end);
            if (left >= right)
                continue;
            const auto first = (left - range.begin).count() * pixels / duration;
            const auto past = ((right - range.begin).count() * pixels + duration - 1) / duration;
            for (auto x = first; x < past; ++x) {
                for (std::size_t m = 0; m < series_.size(); ++m) {
                    const auto value = item.measured.values[m];
                    auto& peak = columns_[x].values[m];
                    if (std::isfinite(value) && !(value <= peak))
                        peak = value;
                }
            }
        }
    }
    const auto spanBudget = std::min<size_t>(pixels, 4 * (parts[0].size() + parts[1].size()) + 1);
    for (unsigned m = 0; m < series_.size(); ++m) {
        auto& series = series_[m];
        series.clear();
        if (series.capacity() < spanBudget)
            series.reserve(std::min<size_t>(pixels, std::max(spanBudget, 2 * series.capacity())));
        for (unsigned x = 0; x < columns_.size(); ++x) {
            const auto peak = columns_[x].values[m];
            if (!std::isfinite(peak))
                continue;
            if (!(peak <= peaks_.values[m]))
                peaks_.values[m] = peak;
            if (!series.empty() && series.back().past == x && series.back().peak == peak)
                series.back().past = x + 1;
            else
                series.push_back({x, x + 1, peak});
        }
    }
}
} // namespace procglass
