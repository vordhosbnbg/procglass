#include "app/ScalarWindow.hpp"
#include "app/FrameWork.hpp"
#include <bit>
#include <cmath>
#include <limits>

namespace procglass {
namespace {
constexpr double missing = -std::numeric_limits<double>::infinity();

template <class T, class Before> std::size_t lower(PlotParts<T> parts, Before before) {
    std::size_t base{};
    for (auto part : parts.parts) {
        if (!part.empty() && !before(part.back())) {
            if (!before(part.front()))
                return base;
            return base +
                   static_cast<std::size_t>(std::partition_point(part.begin(), part.end(), before) - part.begin());
        }
        base += part.size();
    }
    return base;
}
bool joins(const PlotSpan& a, const PlotSpan& b) {
    return a.end == b.begin && a.peak == b.peak;
}
} // namespace

template <class T>
void ScalarWindow::sync(const IntervalRing<T>& ring, PlotParts<T> all, Metric metric, std::size_t adapter, bool reset) {
    if (all.empty()) {
        synced_ = 0;
        return;
    }
    const auto first = ring.serialOf(all[0]), past = first + all.size();
    const auto leaves = std::bit_ceil(ring.capacity());
    if (!reset && synced_ == past && tree_.size() == 2 * leaves)
        return;
    const bool rebuild = reset || synced_ < first || tree_.size() != 2 * leaves;
    if (rebuild) {
        tree_.assign(2 * leaves, missing);
        FrameWork::scan();
    }
    const auto from = rebuild ? first : synced_;
    if (auto* work = FrameWork::current)
        work->scalarReadings += past - from;
    for (auto serial = from; serial < past; ++serial) {
        auto slot = leaves + (serial & (leaves - 1));
        const auto value = all[serial - first].value(metric, adapter);
        tree_[slot] = std::isfinite(value) ? value : missing;
        if (!rebuild) {
            for (slot /= 2; slot; slot /= 2) {
                const auto best = std::max(tree_[2 * slot], tree_[2 * slot + 1]);
                if (tree_[slot] == best)
                    break;
                tree_[slot] = best;
            }
        }
    }
    if (rebuild)
        for (auto slot = leaves - 1; slot; --slot)
            tree_[slot] = std::max(tree_[2 * slot], tree_[2 * slot + 1]);
    synced_ = past;
}

double ScalarWindow::maximum(std::uint64_t first, std::size_t count) const {
    const auto leaves = tree_.size() / 2;
    const auto begin = first & (leaves - 1), end = begin + count;
    if (count == 1)
        return tree_[leaves + begin];
    double best = missing;
    const auto include = [&](std::size_t lo, std::size_t hi) {
        for (lo += leaves, hi += leaves; lo < hi; lo /= 2, hi /= 2) {
            if (lo & 1)
                best = std::max(best, tree_[lo++]);
            if (hi & 1)
                best = std::max(best, tree_[--hi]);
        }
    };
    include(begin, std::min(end, leaves));
    if (end > leaves)
        include(0, end - leaves);
    return best;
}

void ScalarWindow::Edge::add(PlotSpan span) {
    if (count && joins(spans[count - 1], span))
        spans[count - 1].end = span.end;
    else {
        assert(count < spans.size());
        spans[count++] = span;
    }
}

template <class T> void ScalarWindow::clip(Edge& edge, PlotSpan span, PlotParts<T> raw, Milliseconds width) const {
    const auto& first = raw[0];
    const auto& last = raw[raw.size() - 1];
    const auto begin = std::max(span.begin, first.begin), end = std::min(span.end, last.end);
    const auto lowerBegin = [&](Milliseconds t) { return lower(raw, [&](const T& item) { return item.begin < t; }); };
    auto middle = begin;
    if (begin > span.begin) {
        // Only a prefix of this canonical run has lost earlier observations. A long
        // incoming reading starts a separate group even if its start is in this bucket.
        const auto boundary = begin + std::min(end - begin, width - begin % width);
        auto past = lowerBegin(boundary);
        if (past > 1 && raw[past - 1].end - raw[past - 1].begin > width)
            --past;
        middle = raw[past - 1].end;
        edge.add({begin, middle, maximum(first_, past)});
        if (middle == end)
            return;
    }
    if (end < span.end) {
        const auto from = last.end - last.begin > width ? raw.size() - 1
                                                        : lowerBegin(std::max(middle, last.begin - last.begin % width));
        const auto boundary = raw[from].begin;
        if (middle < boundary)
            edge.add({middle, boundary, span.peak});
        edge.add({boundary, end, maximum(first_ + from, raw.size() - from)});
    } else
        edge.add({middle, end, span.peak});
}

template <class T>
void ScalarWindow::select(PlotParts<T> raw, std::uint64_t first, PlotParts<PlotSpan> captured, Milliseconds width) {
    first_ = first;
    count_ = raw.size();
    firstBegin_ = count_ ? raw[0].begin : Milliseconds{};
    left_.count = right_.count = 0;
    middleFrom_ = middleCount_ = 0;
    peak_ = count_ ? maximum(first, count_) : missing;
    if (peak_ == missing) {
        peak_ = noReading;
        return;
    }
    const auto end = raw[count_ - 1].end;
    auto lo = lower(captured, [&](const PlotSpan& span) { return span.end <= firstBegin_; });
    auto hi = lower(captured, [&](const PlotSpan& span) { return span.begin < end; });
    assert(lo < hi);
    if (captured[lo].begin < firstBegin_)
        clip(left_, captured[lo++], raw, width);
    if (lo < hi && end < captured[hi - 1].end)
        clip(right_, captured[--hi], raw, width);
    if (lo < hi && left_.count && joins(left_.spans[left_.count - 1], captured[lo]))
        left_.spans[left_.count - 1].end = captured[lo++].end;
    if (lo < hi && right_.count && joins(captured[hi - 1], right_.spans[0]))
        right_.spans[0].begin = captured[--hi].begin;
    if (lo == hi && left_.count && right_.count && joins(left_.spans[left_.count - 1], right_.spans[0]))
        right_.spans[0].begin = left_.spans[--left_.count].begin;
    middleFrom_ = lo;
    middleCount_ = hi - lo;
}

ChartView ScalarWindow::view(PlotParts<PlotSpan> captured) const {
    auto from = middleFrom_, remaining = middleCount_;
    for (auto& part : captured.parts) {
        const auto skip = std::min(part.size(), from);
        part = part.subspan(skip, std::min(part.size() - skip, remaining));
        from -= skip;
        remaining -= part.size();
    }
    return {std::span(left_.spans).first(left_.count), captured, std::span(right_.spans).first(right_.count)};
}

template void ScalarWindow::sync(const IntervalRing<GpuActivityInterval>&, PlotParts<GpuActivityInterval>, Metric,
                                 std::size_t, bool);
template void ScalarWindow::select(PlotParts<GpuActivityInterval>, std::uint64_t, PlotParts<PlotSpan>, Milliseconds);
template void ScalarWindow::sync(const IntervalRing<GpuCounterInterval>&, PlotParts<GpuCounterInterval>, Metric,
                                 std::size_t, bool);
template void ScalarWindow::select(PlotParts<GpuCounterInterval>, std::uint64_t, PlotParts<PlotSpan>, Milliseconds);
template void ScalarWindow::sync(const IntervalRing<HardwareInterval>&, PlotParts<HardwareInterval>, Metric,
                                 std::size_t, bool);
template void ScalarWindow::sync(const IntervalRing<IoInterval>&, PlotParts<IoInterval>, Metric, std::size_t, bool);
template void ScalarWindow::sync(const IntervalRing<VramInterval>&, PlotParts<VramInterval>, Metric, std::size_t, bool);
template void ScalarWindow::sync(const IntervalRing<GaugeInterval>&, PlotParts<GaugeInterval>, Metric, std::size_t,
                                 bool);
template void ScalarWindow::select(PlotParts<HardwareInterval>, std::uint64_t, PlotParts<PlotSpan>, Milliseconds);
template void ScalarWindow::select(PlotParts<IoInterval>, std::uint64_t, PlotParts<PlotSpan>, Milliseconds);
template void ScalarWindow::select(PlotParts<VramInterval>, std::uint64_t, PlotParts<PlotSpan>, Milliseconds);
template void ScalarWindow::select(PlotParts<GaugeInterval>, std::uint64_t, PlotParts<PlotSpan>, Milliseconds);
} // namespace procglass
