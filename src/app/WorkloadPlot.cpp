#include "app/WorkloadPlot.hpp"
#include <bit>

namespace procglass {
namespace {
template <class Values> void maximize(Values& destination, const Values& source) {
    for (unsigned m = 0; m < source.size(); ++m)
        destination[m] = std::max(destination[m], source[m]);
}
} // namespace

// Query complete subtrees covering [begin,end) in the circular array of leaves.
void WorkloadPlot::include(std::size_t begin, std::size_t end) {
    begin += tree_.size() / 2;
    end += tree_.size() / 2;
    while (begin < end) {
        if (begin & 1)
            maximize(maxima_, tree_[begin++]);
        if (end & 1)
            maximize(maxima_, tree_[--end]);
        begin /= 2;
        end /= 2;
    }
}

PlotParts<WorkSpan> WorkloadPlot::prepare(const IntervalRing<WorkSpan>& history, TimeRange range, bool markPeaks,
                                          bool showResident) {
    const PlotParts all{history.intervals()};
    const PlotParts visible{history.intervals(range.begin, range.end)};
    if (source_ != history.identity()) {
        source_ = history.identity();
        synced_ = visibleFrom_ = visibleTo_ = 0;
        maxima_ = {};
        for (auto& peak : peaks_)
            peak.reset();
    }
    if (!all.empty()) {
        const auto first = history.serialOf(all[0]);
        const auto latest = first + all.size() - 1;
        const auto leaves = std::bit_ceil(history.capacity());
        if (tree_.size() != 2 * leaves) {
            tree_.resize(2 * leaves);
            synced_ = 0;
        }
        if (latest != synced_) {
            if (synced_ < first)
                FrameWork::scan();
            const auto start = synced_ < first ? 0 : static_cast<std::size_t>(synced_ + 1 - first);
            for (auto i = start; i < all.size(); ++i) {
                auto node = leaves + ((first + i) & (leaves - 1));
                for (unsigned m = 0; m < maxima_.size(); ++m)
                    tree_[node][m] = all[i].values[m].sum;
                while (node > 1) {
                    node /= 2;
                    tree_[node] = tree_[node * 2];
                    maximize(tree_[node], tree_[node * 2 + 1]);
                }
            }
            synced_ = latest;
        }
        const auto from = visible.empty() ? 0 : history.serialOf(visible[0]);
        const auto to = from + visible.size();
        if (visibleFrom_ != from || visibleTo_ != to) {
            maxima_ = {};
            const auto begin = static_cast<std::size_t>(from & (leaves - 1));
            const auto end = begin + visible.size();
            include(begin, std::min(leaves, end));
            if (end > leaves)
                include(0, end - leaves);
            visibleFrom_ = from;
            visibleTo_ = to;
        }
    } else {
        maxima_ = {};
        visibleFrom_ = visibleTo_ = 0;
    }
    for (unsigned m = 0; m < peaks_.size(); ++m) {
        const auto metric = static_cast<WorkMetric>(m);
        if (markPeaks && (showResident || (metric != WorkMetric::resident && metric != WorkMetric::swap))) {
            peaks_[m].prepare(history, range, 0, [m](const auto& item) {
                const auto& reading = item.values[m];
                const auto value = reading.reported ? reading.sum : noReading;
                return std::pair{value, value};
            });
        } else
            peaks_[m].reset();
    }
    return visible;
}
} // namespace procglass
