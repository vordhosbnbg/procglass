#include "app/HardwarePlot.hpp"
#include "app/FrameWork.hpp"

#include <cmath>

namespace procglass {
namespace {
template <class History> auto visibleParts(const History& history, TimeRange range) {
    auto parts = history.intervals();
    for (auto& part : parts) {
        const auto first =
            std::partition_point(part.begin(), part.end(), [&](const auto& i) { return i.end <= range.begin; });
        const auto past = std::partition_point(first, part.end(), [&](const auto& i) { return i.begin < range.end; });
        part = {first, past};
    }
    return parts;
}
Milliseconds bucketWidth(TimeRange range, int pixels) {
    return std::max(Milliseconds{1}, (range.end - range.begin) / std::clamp(pixels, 1, 2048));
}
} // namespace

void CpuStackPlot::append(const CpuStackFrame& frame) {
    auto next = head_ + count_;
    if (next >= spans_.size())
        next -= spans_.size();
    if (count_) {
        auto& last = spans_[next ? next - 1 : spans_.size() - 1];
        if (last.end == frame.begin && frame.end - frame.begin <= bucket_ &&
            last.begin / bucket_ == frame.begin / bucket_) {
            last.end = frame.end;
            if (frame.machineFraction() > last.peak.machineFraction())
                last.peak = frame;
            return;
        }
    }
    assert(count_ < spans_.size());
    spans_[next] = {frame.begin, frame.end, frame};
    ++count_;
}

void CpuStackPlot::advanceFront(const CpuStackHistory& history, const CpuStackFrame& first,
                                const std::array<std::span<const CpuStackFrame>, 2>& visible) {
    // The first visible serial overlaps the cache, so at least one group survives.
    while (spans_[head_].end <= first.begin) {
        if (++head_ == spans_.size())
            head_ = 0;
        --count_;
    }
    auto& front = spans_[head_];
    if (front.begin == first.begin)
        return;
    // Clipping a long observation can move its beginning into the following group's bucket.
    // All starts in the old group shared one bucket, so only its final observation can cross.
    if (first.begin / bucket_ != front.begin / bucket_ && first.end / bucket_ == first.begin / bucket_ && count_ > 1) {
        assert(front.end == first.end);
        const auto next = head_ + 1 == spans_.size() ? 0 : head_ + 1;
        auto& following = spans_[next];
        if (following.begin == first.end) {
            const auto* join = history.at(first.end);
            if (join && join->end - join->begin <= bucket_) {
                following.begin = first.begin;
                if (first.machineFraction() >= following.peak.machineFraction())
                    following.peak = first;
                head_ = next;
                --count_;
                return;
            }
        }
    }
    front.begin = first.begin;
    if (front.peak.serial > first.serial)
        return;
    const bool departed = front.peak.serial < first.serial;
    front.peak = first;
    // Only the leading partial bucket can have lost its representative.
    if (departed && first.end < front.end) {
        FrameWork::scan();
        for (auto part : visible)
            for (const auto& frame : part) {
                if (frame.begin >= front.end)
                    return;
                if (frame.machineFraction() > front.peak.machineFraction())
                    front.peak = frame;
            }
    }
}

void CpuStackPlot::prepare(const CpuStackHistory& history, TimeRange range, int pixels) {
    const auto visible = visibleParts(history, range);
    const auto& leading = visible[0].empty() ? visible[1] : visible[0];
    const auto& trailing = visible[1].empty() ? visible[0] : visible[1];
    if (leading.empty()) {
        head_ = count_ = 0;
        return;
    }
    const auto& first = leading.front();
    const auto& last = trailing.back();
    const auto bucket = bucketWidth(range, pixels);
    const bool sameSource = count_ && source_ == history.identity() && bucket == bucket_;
    if (sameSource && first.serial == first_ && last.serial == last_ && first.begin == firstBegin_)
        return;

    const bool reuse = sameSource && first.serial >= first_ && first.serial <= last_ && last.serial >= last_;
    if (reuse)
        advanceFront(history, first, visible);
    else {
        FrameWork::scan();
        head_ = count_ = 0;
        spans_.resize(history.capacity());
    }
    bucket_ = bucket;
    for (auto part : visible) {
        if (reuse)
            part = stackFramesAfter(part, last_);
        for (const auto& frame : part)
            append(frame);
    }
    source_ = history.identity();
    first_ = first.serial;
    last_ = last.serial;
    firstBegin_ = first.begin;
}

void HardwarePlot::Series::trimFront(Milliseconds time) {
    while (!spans.empty() && spans.front().end <= time)
        spans.popFront();
    if (!spans.empty())
        spans.front().begin = std::max(spans.front().begin, time);
}

void HardwarePlot::Series::trimBack(Milliseconds time) {
    while (!spans.empty() && spans.back().begin >= time)
        spans.popBack();
    if (!spans.empty())
        spans.back().end = std::min(spans.back().end, time);
}

void HardwarePlot::Series::addBack(PlotSpan span, std::size_t limit) {
    if (!spans.empty() && spans.back().end == span.begin && spans.back().peak == span.peak)
        spans.back().end = span.end;
    else
        spans.pushBack(span, limit);
}

void HardwarePlot::Series::addFront(PlotSpan span, std::size_t limit) {
    if (!spans.empty() && spans.front().begin == span.end && spans.front().peak == span.peak)
        spans.front().begin = span.begin;
    else
        spans.pushFront(span, limit);
}

template <class T>
bool HardwarePlot::Series::update(const IntervalRing<T>& input, PlotParts<T> visible, Metric metric,
                                  std::size_t adapter, Milliseconds width) {
    const bool same = ring == &input && source == input.identity() && slot == adapter && width == bucket;
    ring = &input;
    source = input.identity();
    slot = adapter;
    bucket = width;
    if (visible.empty()) {
        const bool changed = !same || last;
        spans.clear();
        maxima.clear();
        first = last = 0;
        return changed;
    }

    const auto count = visible.size();
    const auto& leading = visible[0];
    const auto start = input.serialOf(leading);
    const auto finish = start + count - 1;
    if (same && first == start && last == finish && firstBegin == leading.begin)
        return false;
    const bool reuse = same && start >= first && start <= last && finish >= last;
    const auto added = reuse ? static_cast<std::size_t>(last - start + 1) : 0;
    const bool leftChanged = reuse && (first != start || firstBegin != leading.begin);
    first = start;
    last = finish;
    firstBegin = leading.begin;
    if (reuse) {
        trimFront(leading.begin);
        while (!maxima.empty() && maxima.front().end <= leading.begin)
            maxima.popFront();
    } else {
        FrameWork::scan();
        spans.clear();
        maxima.clear();
    }

    // Only the capture-aligned bucket touching the old tail can change when more readings arrive.
    auto tail = added;
    PlotSpan group{};
    if (added && added < count && visible[added].begin == visible[added - 1].end &&
        visible[added].end - visible[added].begin <= width &&
        visible[added].begin / width == visible[added - 1].begin / width) {
        if (openGroup.begin < openGroup.end && openGroup.begin >= leading.begin) {
            group = openGroup;
            trimBack(group.begin);
        } else {
            // Both edges can share a bucket at coarse zoom after its original start leaves the view.
            const auto boundary = (visible[added].begin / width) * width;
            while (tail && visible[tail - 1].begin >= boundary)
                --tail;
            trimBack(visible[tail].begin);
            FrameWork::scan();
        }
    }
    const auto limit = input.capacity();
    if (auto* work = FrameWork::current)
        work->scalarReadings += count - tail;
    for (auto i = tail; i < count; ++i) {
        const auto& item = visible[i];
        const double value = item.value(metric, adapter);
        if (!std::isfinite(value))
            continue;
        if (i >= added) {
            while (!maxima.empty() && maxima.back().value <= value)
                maxima.popBack();
            maxima.pushBack({item.end, value}, limit);
        }
        if (group.begin < group.end && group.end == item.begin && item.end - item.begin <= width &&
            group.begin / width == item.begin / width) {
            group.end = item.end;
            group.peak = std::max(group.peak, value);
        } else {
            if (group.begin < group.end)
                addBack(group, limit);
            group = {item.begin, item.end, value};
        }
    }
    if (group.begin < group.end)
        addBack(group, limit);
    if (tail < count)
        openGroup = group;

    // A long first reading occupies its own group. Shorter readings can share a bucket with
    // expired values. Rebuild that leading bucket up to the untouched suffix, preserving gaps.
    if (leftChanged && tail && leading.end - leading.begin <= width) {
        const auto key = leading.begin / width;
        std::size_t past = 1;
        while (past < count && visible[past].begin / width == key)
            ++past;
        const auto cutoff = visible[past - 1].end;
        if (openGroup.begin < cutoff)
            openGroup = {};
        trimFront(cutoff);
        FrameWork::scan();
        if (auto* work = FrameWork::current)
            work->scalarReadings += past;
        group = {};
        bool join = false;
        while (past) {
            const auto& item = visible[--past];
            const double value = item.value(metric, adapter);
            if (!std::isfinite(value))
                continue;
            if (join && item.end == group.begin) {
                group.begin = item.begin;
                group.peak = std::max(group.peak, value);
            } else {
                if (group.begin < group.end)
                    addFront(group, limit);
                group = {item.begin, item.end, value};
            }
            join = item.end - item.begin <= width;
        }
        if (group.begin < group.end)
            addFront(group, limit);
    }
    return true;
}

void HardwarePlot::prepare(const HardwareHistory& history, Milliseconds latest, TimeRange range, int pixels,
                           std::size_t gpuSlot, std::size_t ioSlot, std::uint32_t metrics, bool markPeaks) {
    const auto aggregate = PlotParts{visibleParts(history, range)};
    const auto width = bucketWidth(range, pixels);
    for (unsigned m = 0; m < series_.size(); ++m) {
        const auto bit = 1u << m;
        const auto metric = static_cast<Metric>(m);
        auto& series = series_[m];
        if (!(metrics & bit) || (metric >= Metric::gpuBusy && gpuSlot >= GpuPercentages::capacity)) {
            if (metrics_ & bit && series.ring)
                series = {};
            continue;
        }
        bool found = false;
        history.forMetric(
            metric, gpuSlot,
            [&](const auto& ring) {
                found = true;
                const auto visible = [&] {
                    if constexpr (std::is_same_v<std::decay_t<decltype(ring)>, IntervalRing<HardwareInterval>>)
                        return aggregate;
                    else
                        return PlotParts{visibleParts(ring, range)};
                }();
                const auto adapter = metric == Metric::gpuBusy ? gpuSlot : 0;
                const auto changed = series.update(ring, visible, metric, adapter, width);
                if (!markPeaks || metric == Metric::ramTotal || metric == Metric::vramTotal) {
                    series.labels = {};
                    return;
                }
                const auto full = PlotParts{ring.intervals()};
                const auto newest = full.empty() ? 0 : ring.serialOf(full[full.size() - 1]);
                const auto oldest = full.empty() ? Milliseconds{} : full[0].begin;
                bool boundaryChanged = previousRange_.begin != range.begin || previousRange_.end != range.end;
                if (boundaryChanged && !visible.empty()) {
                    const auto a = visible[0].begin, b = visible[visible.size() - 1].end;
                    boundaryChanged =
                        (range.begin != previousRange_.begin && std::min(range.begin, previousRange_.begin) <= a) ||
                        ((range.end > b) != (previousRange_.end > b));
                }
                if (!changed && markPeaks_ && latest_ == latest && !boundaryChanged && newest == series.labelsNewest &&
                    oldest == series.labelsOldest)
                    return;
                series.labelsNewest = newest;
                series.labelsOldest = oldest;
                series.labels = {};
                FrameWork::scan();
                PeakFinder finder(range, series.labels, m);
                for (auto part : full.parts) {
                    auto it = std::partition_point(part.begin(), part.end(),
                                                   [&](const auto& i) { return i.begin < range.begin; });
                    if (it != part.begin())
                        --it;
                    for (; it != part.end(); ++it) {
                        const auto& item = *it;
                        if (item.begin >= range.end && !finder.pendingInRange())
                            break;
                        const auto value = item.value(metric, adapter);
                        finder.observe(item.begin, item.end, value);
                        const auto endpoint = item.endValue(metric, adapter);
                        if (std::isfinite(value) && std::isfinite(endpoint) && endpoint != value)
                            finder.observe(item.end, item.end, endpoint);
                    }
                }
                finder.finish();
            },
            ioSlot);
        if (!found && series.ring)
            series = {};
    }
    previousRange_ = range;
    latest_ = latest;
    metrics_ = metrics;
    markPeaks_ = markPeaks;
}
} // namespace procglass
