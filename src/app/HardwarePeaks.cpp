#include "app/HardwarePeaks.hpp"
#include <bit>

namespace procglass {
void HardwarePeaks::append(std::uint64_t event, Milliseconds begin, Milliseconds end, double value, std::size_t limit) {
    if (!runs_.empty() && runs_.back().end == begin && runs_.back().value == value) {
        runs_.back().end = end;
        runs_.back().last = event;
    } else
        runs_.pushBack({begin, end, value, event, event}, limit);
}

void HardwarePeaks::expire(std::uint64_t first, Milliseconds begin) {
    while (!runs_.empty() && runs_.front().last < first) {
        runs_.popFront();
        ++base_;
    }
    if (!runs_.empty() && runs_.front().first <= first) {
        runs_.front().first = first;
        runs_.front().begin = begin;
    }
}

void HardwarePeaks::consider(PlotParts<Run> runs, std::size_t i, unsigned series, ChartPeaks& peaks) {
    const auto& run = runs[i];
    if (run.value <= 0)
        return;
    const bool left = i && runs[i - 1].end == run.begin;
    const bool right = i + 1 < runs.size() && runs[i + 1].begin == run.end;
    if ((left && runs[i - 1].value >= run.value) || (right && runs[i + 1].value >= run.value))
        return;
    // A flat, isolated run only identifies a summit if it was a single observation.
    if (left || right || run.first == run.last)
        peaks.add({run.begin, run.value, run.value, series});
}

const ChartPeaks& HardwarePeaks::block(PlotParts<Run> runs, std::size_t i, unsigned series) {
    const auto needed = runs.size() / blockSize + 2;
    if (blocks_.size() < needed)
        blocks_.resize(std::bit_ceil(needed));
    const auto number = (base_ + i) / blockSize;
    auto& entry = blocks_[number & (blocks_.size() - 1)];
    if (entry.number != number) {
        entry.number = number;
        entry.peaks = {};
        for (auto j = i; j < i + blockSize; ++j)
            consider(runs, j, series, entry.peaks);
    }
    return entry.peaks;
}

void HardwarePeaks::select(TimeRange range, unsigned series, bool dirtyHead, std::uint64_t dirtyTail) {
    const auto runs = runs_.view();
    const auto lower = [&](Milliseconds t) -> std::size_t {
        std::size_t offset = 0;
        for (const auto part : runs.parts) {
            if (!part.empty() && part.back().begin >= t) {
                if (part.front().begin >= t)
                    return offset;
                const auto it =
                    std::partition_point(part.begin(), part.end(), [&](const Run& r) { return r.begin < t; });
                return offset + static_cast<std::size_t>(it - part.begin());
            }
            offset += part.size();
        }
        return offset;
    };
    auto i = lower(range.begin);
    const auto end = lower(range.end);
    if (queried_ && from_ == base_ + i && past_ == base_ + end && (!dirtyHead || i) && past_ <= dirtyTail)
        return;
    queried_ = true;
    from_ = base_ + i;
    past_ = base_ + end;
    labels_ = {};
    while (i < end) {
        // Both neighbouring runs must exist before a full block becomes immutable.
        if (i && (base_ + i) % blockSize == 0 && i + blockSize <= end && i + blockSize < runs.size()) {
            for (auto peak : block(runs, i, series).entries())
                labels_.add(peak);
            i += blockSize;
        } else {
            consider(runs, i, series, labels_);
            ++i;
        }
    }
}
} // namespace procglass
