#pragma once
#include "app/ChartSpans.hpp"
#include "app/TimelineView.hpp"
#include <optional>

namespace procglass {
// The interior of a visible capture-aligned bucket sequence is identical to the full
// capture. A partial boundary bucket can change height and split from or join its
// neighbour. At most two visible spans at either end need a different instance.
struct ChartSlice {
    ChartSpans::Slot first{};
    unsigned count{};
    bool hasEdges{};
    std::array<ChartInstance, 4> edges{};

    static std::optional<ChartSlice> select(const ChartSpans& captured, PlotParts<PlotSpan> visible, TimeRange range) {
        ChartSlice slice;
        if (visible.empty())
            return slice;
        const auto all = captured.view();
        slice.count = static_cast<unsigned>(visible.size());
        const auto locate = [&](Milliseconds begin) {
            std::size_t base = 0;
            for (auto part : all.parts) {
                const auto it = std::partition_point(part.begin(), part.end(),
                                                     [&](const PlotSpan& span) { return span.end <= begin; });
                if (it != part.end())
                    return base + static_cast<std::size_t>(it - part.begin());
                base += part.size();
            }
            return base;
        };
        const auto matches = [&](std::size_t i, std::size_t j) {
            if (j >= all.size())
                return false;
            const auto &v = visible[i], &a = all[j];
            return v.peak == a.peak && std::max(v.begin, range.begin) == std::max(a.begin, range.begin) &&
                   std::min(v.end, range.end) == std::min(a.end, range.end);
        };
        auto start = locate(std::max(range.begin, visible[0].begin));
        if (matches(0, start) && matches(slice.count - 1, start + slice.count - 1)) {
            slice.first = captured.range().begin + static_cast<ChartSpans::Slot>(start);
            return slice;
        }
        slice.hasEdges = true;
        if (slice.count <= 4) {
            for (unsigned i = 0; i < slice.count; ++i)
                slice.edges[i] = chartInstance(visible, i);
            return slice;
        }
        start = locate(visible[2].begin);
        if (!matches(2, start) || !matches(slice.count - 3, start + slice.count - 5))
            return std::nullopt;
        slice.first = captured.range().begin + static_cast<ChartSpans::Slot>(start) - 2;
        slice.edges = {chartInstance(visible, 0), chartInstance(visible, 1), chartInstance(visible, slice.count - 2),
                       chartInstance(visible, slice.count - 1)};
        return slice;
    }
};
} // namespace procglass
