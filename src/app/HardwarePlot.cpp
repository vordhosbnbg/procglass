#include "app/HardwarePlot.hpp"
#include "app/FrameWork.hpp"

#include <atomic>
#include <bit>
#include <cmath>
#include <numeric>

namespace procglass {
namespace {
constexpr bool usesAdapter(Metric metric) {
    return (metric >= Metric::gpuBusy && metric <= Metric::vramTotal) || metric == Metric::gpuTemperature ||
           isEngineMetric(metric) || metric == Metric::gpuResident;
}
Milliseconds bucketWidth(TimeRange range, int pixels) {
    return std::max(Milliseconds{1}, (range.end - range.begin) / std::clamp(pixels, 1, 2048));
}
template <class T>
void preparePeaks(RecordedPeaks& peaks, const IntervalRing<T>& ring, TimeRange range, Metric metric, std::size_t slot) {
    peaks.prepare(ring, range, static_cast<unsigned>(metric),
                  [&](const auto& item) { return std::pair{item.value(metric, slot), item.endValue(metric, slot)}; });
}
} // namespace

PlotParts<StackSpan> CpuStackPlot::captured() const {
    const std::span<const StackSpan> all(spans_);
    const auto tail = std::min(count_, all.size() - head_);
    return {{all.subspan(head_, tail), all.first(count_ - tail)}};
}

std::array<std::span<const StackSpan>, 4> CpuStackPlot::parts() const {
    std::array<std::span<const StackSpan>, 4> out{};
    unsigned n = 0;
    if (left_)
        out[n++] = {&*left_, 1};
    auto skip = visibleFrom_ + left_.has_value();
    auto remaining = visibleCount_ - left_.has_value() - right_.has_value();
    for (auto part : captured().parts) {
        const auto start = std::min(skip, part.size());
        const auto length = std::min(remaining, part.size() - start);
        if (length)
            out[n++] = part.subspan(start, length);
        skip -= start;
        remaining -= length;
    }
    if (right_)
        out[n] = {&*right_, 1};
    return out;
}

const StackSpan* CpuStackPlot::at(Milliseconds time) const {
    for (auto part : parts()) {
        const auto it =
            std::partition_point(part.begin(), part.end(), [&](const StackSpan& span) { return span.end <= time; });
        if (it != part.end())
            return it->begin <= time ? &*it : nullptr;
    }
    return nullptr;
}

void CpuStackPlot::sizeIndex(unsigned capacity) {
    static_assert(CpuStackHistory::maxFrames <= UINT16_MAX);
    spans_.reserve(capacity);
    spans_.resize(capacity);
    const auto leaves = std::bit_ceil(capacity);
    busy_.assign(leaves, -1.);
    groupSlots_.resize(leaves);
    winners_.resize(2 * leaves);
    std::iota(winners_.begin() + leaves, winners_.end(), std::uint16_t{});
    for (auto node = leaves - 1; node > 0; --node)
        winners_[node] = winners_[node * 2];
}

void CpuStackPlot::index(const CpuStackFrame& frame) {
    const auto slot = frame.serial & (busy_.size() - 1);
    busy_[slot] = frame.machineFraction();
    for (auto node = (busy_.size() + slot) / 2; node > 0; node /= 2) {
        const auto left = winners_[node * 2], right = winners_[node * 2 + 1];
        const auto best = busy_[right] > busy_[left] ? right : left;
        if (winners_[node] == best && best != slot)
            break;
        winners_[node] = best;
    }
}

// Inclusive serial interval. Tree nodes choose the earliest equal maximum in physical order.
// Compare offsets from the requested first frame to preserve that tie rule across a ring wrap.
std::uint64_t CpuStackPlot::strongestSerial(std::uint64_t first, std::uint64_t last) const {
    const auto leaves = busy_.size();
    const auto mask = leaves - 1;
    const auto begin = first & mask;
    const auto end = begin + last - first + 1;
    auto best = begin;
    const auto consider = [&](std::uint16_t slot) {
        if (busy_[slot] > busy_[best] ||
            (busy_[slot] == busy_[best] && ((slot - begin) & mask) < ((best - begin) & mask)))
            best = slot;
    };
    const auto include = [&](std::size_t lo, std::size_t hi) {
        for (lo += leaves, hi += leaves; lo < hi; lo /= 2, hi /= 2) {
            if (lo & 1)
                consider(winners_[lo++]);
            if (hi & 1)
                consider(winners_[--hi]);
        }
    };
    include(begin, std::min(end, leaves));
    if (end > leaves)
        include(0, end - leaves);
    return first + ((best - begin) & mask);
}

void CpuStackPlot::append(const CpuStackFrame& frame, Milliseconds& tailBucketStart) {
    auto next = head_ + count_;
    if (next >= spans_.size())
        next -= spans_.size();
    auto& slot = groupSlots_[frame.serial & (groupSlots_.size() - 1)];
    if (count_ && bucket_ > Milliseconds{1}) {
        const auto previous = next ? next - 1 : spans_.size() - 1;
        auto& last = spans_[previous];
        if (last.end == frame.begin && frame.end - frame.begin <= bucket_ && frame.begin - tailBucketStart < bucket_) {
            slot = static_cast<std::uint16_t>(previous);
            last.end = frame.end;
            const auto mask = busy_.size() - 1;
            if (busy_[frame.serial & mask] > busy_[last.peak.serial & mask])
                last.peak = frame;
            return;
        }
    }
    if (bucket_ > Milliseconds{1})
        tailBucketStart = frame.begin - frame.begin % bucket_;
    assert(count_ < spans_.size());
    slot = static_cast<std::uint16_t>(next);
    spans_[next] = {frame.begin, frame.end, frame};
    ++count_;
}

void CpuStackPlot::advanceFront(const CpuStackHistory& history, const CpuStackFrame& first) {
    // The first visible serial overlaps the cache, so at least one group survives.
    while (spans_[head_].end <= first.begin) {
        if (++head_ == spans_.size())
            head_ = 0;
        --count_;
        ++firstGroup_;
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
                groupSlots_[first.serial & (groupSlots_.size() - 1)] = static_cast<std::uint16_t>(next);
                head_ = next;
                --count_;
                ++firstGroup_;
                return;
            }
        }
    }
    front.begin = first.begin;
    if (front.peak.serial > first.serial)
        return;
    if (front.peak.serial == first.serial || first.end == front.end)
        front.peak = first;
    else {
        const auto last = history.at(front.end - Milliseconds{1})->serial;
        const PlotParts all{history.intervals()};
        front.peak = all[strongestSerial(first.serial, last) - all[0].serial];
    }
}

void CpuStackPlot::select(const CpuStackHistory& history, PlotParts<CpuStackFrame> all, TimeRange range) {
    const PlotParts visible{history.intervals(range.begin, range.end)};
    if (visible.empty()) {
        visibleCount_ = 0;
        left_.reset();
        right_.reset();
        return;
    }
    const auto& first = visible[0];
    const auto& last = visible[visible.size() - 1];
    const auto offset = first.serial - all[0].serial;
    const auto past = offset + visible.size();
    leadingEdge_ = {offset ? all[offset - 1].end : Milliseconds::min(), first.end};
    trailingEdge_ = {last.begin, past < all.size() ? all[past].begin : Milliseconds::max()};
    left_.reset();
    right_.reset();
    const auto groups = captured();
    const auto ordinal = [&](std::uint64_t serial) {
        const auto slot = groupSlots_[serial & (groupSlots_.size() - 1)];
        return slot >= head_ ? slot - head_ : slot + spans_.size() - head_;
    };
    visibleFrom_ = ordinal(first.serial);
    const auto back = ordinal(last.serial);
    visibleCount_ = back - visibleFrom_ + 1;
    // The full capture and the selected observations share every interior group. Only the
    // partial edge groups can have lost their representative, and both edges can be in one group.
    const auto clip = [&](StackSpan group) {
        group.begin = std::max(group.begin, first.begin);
        group.end = std::min(group.end, last.end);
        if (group.peak.serial < first.serial || group.peak.serial > last.serial) {
            const auto lo = group.begin == first.begin ? first.serial : history.at(group.begin)->serial;
            const auto hi = group.end == last.end ? last.serial : history.at(group.end - Milliseconds{1})->serial;
            group.peak = visible[strongestSerial(lo, hi) - first.serial];
        }
        return group;
    };
    if (groups[visibleFrom_].begin < first.begin)
        left_ = clip(groups[visibleFrom_]);
    if (groups[back].end > last.end && !(back == visibleFrom_ && left_))
        right_ = clip(groups[back]);
}

bool CpuStackPlot::syncIndex(const CpuStackHistory& history, PlotParts<CpuStackFrame> all) {
    const auto first = all[0].serial;
    const auto latest = all[all.size() - 1].serial;
    const bool overlap = source_ == history.identity() && first <= indexedThrough_ && latest >= indexedThrough_;
    if (!overlap) {
        sizeIndex(history.capacity());
        shortestIncoming_ = Milliseconds::max();
        indexedThrough_ = 0;
        source_ = history.identity();
    }
    if (latest != indexedThrough_) {
        for (auto part : all.parts)
            for (const auto& frame : stackFramesAfter(part, indexedThrough_)) {
                index(frame);
                if (frame.serial != first)
                    shortestIncoming_ = std::min(shortestIncoming_, frame.end - frame.begin);
            }
        indexedThrough_ = latest;
    }
    return overlap;
}

void CpuStackPlot::prepare(const CpuStackHistory& history, TimeRange range, int pixels, bool zooming) {
    const PlotParts all{history.intervals()};
    const bool indexed = !all.empty() && syncIndex(history, all);
    // Joining adjacent observations requires the incoming one to fit in the bucket. At
    // finer zooms the raw groups are identical, including when retention clips the first frame.
    const auto width = bucketWidth(range, pixels);
    const auto bucket = width < shortestIncoming_ ? Milliseconds{1} : width;
    // During an eased resolution change these groups may last only one refresh. Prepare
    // the visible observations at that resolution and preload the capture once the zoom settles.
    const bool transient = zooming && bucket > Milliseconds{1};
    const PlotParts input = transient ? PlotParts{history.intervals(range.begin, range.end)} : all;
    if (input.empty()) {
        head_ = count_ = visibleCount_ = 0;
        left_.reset();
        right_.reset();
        return;
    }
    const auto& first = input[0];
    const auto& last = input[input.size() - 1];
    const bool overlap = indexed && count_ && first.serial >= first_ && first.serial <= last_ && last.serial >= last_;
    const bool rebuild = !overlap || bucket_ != bucket;
    if (rebuild || first.serial != first_ || last.serial != last_ || first.begin != firstBegin_) {
        if (rebuild) {
            FrameWork::scan();
            static std::atomic_uint64_t nextEpoch{1};
            epoch_ = nextEpoch.fetch_add(1, std::memory_order_relaxed);
            firstGroup_ = 0;
            head_ = count_ = 0;
        } else
            advanceFront(history, first);
        bucket_ = bucket;
        Milliseconds tailBucketStart{};
        if (count_ && bucket_ > Milliseconds{1}) {
            const auto begin = captured()[count_ - 1].begin;
            tailBucketStart = begin - begin % bucket_;
        }
        for (auto part : input.parts)
            for (const auto& frame : stackFramesAfter(part, rebuild ? 0 : last_))
                append(frame, tailBucketStart);
        first_ = first.serial;
        last_ = last.serial;
        firstBegin_ = first.begin;
    } else if (!transient && visibleCount_ && leadingEdge_.begin <= range.begin && range.begin < leadingEdge_.end &&
               trailingEdge_.begin < range.end && range.end <= trailingEdge_.end) {
        // Both viewport edges still select the same observations, including across capture gaps.
        return;
    }
    if (transient) {
        visibleFrom_ = 0;
        visibleCount_ = count_;
        left_.reset();
        right_.reset();
        leadingEdge_ = trailingEdge_ = {};
    } else
        select(history, all, range);
}

void HardwarePlot::SpanSeries::trimFront(Milliseconds time) {
    while (!spans.empty() && spans.front().end <= time)
        spans.popFront();
    if (!spans.empty())
        spans.setBegin(std::max(spans.front().begin, time));
}

void HardwarePlot::SpanSeries::trimBack(Milliseconds time) {
    while (!spans.empty() && spans.back().begin >= time)
        spans.popBack();
    if (!spans.empty())
        spans.setEnd(std::min(spans.back().end, time));
}

void HardwarePlot::SpanSeries::addBack(PlotSpan span, std::size_t limit) {
    if (!spans.empty() && spans.back().end == span.begin && spans.back().peak == span.peak)
        spans.setEnd(span.end);
    else
        spans.pushBack(span, limit);
}

void HardwarePlot::SpanSeries::addFront(PlotSpan span, std::size_t limit) {
    if (!spans.empty() && spans.front().begin == span.end && spans.front().peak == span.peak)
        spans.setBegin(span.begin);
    else
        spans.pushFront(span, limit);
}

template <class T>
bool HardwarePlot::SpanSeries::update(const IntervalRing<T>& input, PlotParts<T> visible, Metric metric,
                                      std::size_t adapter, Milliseconds width, PlotDeque<Maximum>* maxima) {
    const bool same = ring == &input && source == input.identity() && slot == adapter && width == bucket;
    ring = &input;
    source = input.identity();
    slot = adapter;
    bucket = width;
    if (visible.empty()) {
        const bool changed = !same || first || last;
        spans.clear();
        if (maxima)
            maxima->clear();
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
        while (maxima && !maxima->empty() && maxima->front().end <= leading.begin)
            maxima->popFront();
    } else {
        FrameWork::scan();
        spans.clear();
        if (maxima)
            maxima->clear();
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
        if (maxima && i >= added) {
            while (!maxima->empty() && maxima->back().value <= value)
                maxima->popBack();
            maxima->pushBack({item.end, value}, limit);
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

void HardwarePlot::prepare(const HardwareHistory& history, TimeRange range, int pixels, std::size_t gpuSlot,
                           std::size_t ioSlot, std::uint64_t metrics, std::uint64_t peakMetrics, ChartCapture capture) {
    const auto aggregate = PlotParts{history.intervals(range.begin, range.end)};
    const auto requestedWidth = bucketWidth(range, pixels);
    for (unsigned m = 0; m < series_.size(); ++m) {
        const auto bit = 1ull << m;
        const auto metric = static_cast<Metric>(m);
        auto& series = series_[m];
        if (!(metrics & bit) || (usesAdapter(metric) && gpuSlot >= GpuPercentages::capacity)) {
            if (metrics_ & bit && (series.ring || series.liveTail))
                series = {};
            continue;
        }
        bool found = false;
        history.forMetric(
            metric, gpuSlot,
            [&](const auto& ring) {
                found = true;
                // Below the shortest incoming reading, no two observations can share a span.
                const auto width = requestedWidth < ring.shortestIncomingDuration() ? Milliseconds{1} : requestedWidth;
                const auto visible = [&] {
                    if constexpr (std::is_same_v<std::decay_t<decltype(ring)>, IntervalRing<HardwareInterval>>)
                        return aggregate;
                    else
                        return PlotParts{ring.intervals(range.begin, range.end)};
                }();
                const auto adapter = metric == Metric::gpuBusy ? gpuSlot : 0;
                const bool newSource =
                    series.ring != &ring || series.source != ring.identity() || series.slot != adapter;
                if (newSource)
                    series.peaks.reset();
                if (capture == ChartCapture::visible) {
                    if (series.window) {
                        series.window.reset();
                        series.ring = nullptr;
                    }
                    series.update(ring, visible, metric, adapter, width, &series.maxima);
                } else {
                    const auto first = visible.empty() ? 0 : ring.serialOf(visible[0]);
                    const auto begin = visible.empty() ? Milliseconds{} : visible[0].begin;
                    const bool reindex = !series.window || newSource;
                    const bool reset = reindex || series.bucket != width;
                    const bool select = reset || !series.window->matches(first, visible.size(), begin);
                    if (select || capture == ChartCapture::following) {
                        const PlotParts all{ring.intervals()};
                        // A historical pan can keep drawing from its resident capture while newer samples arrive.
                        // Expiration can also change the first retained interval's bounds without adding a sample.
                        const bool outside =
                            !visible.empty() &&
                            (first < series.first || first + visible.size() - 1 > series.last ||
                             (&visible[0] == &all[0] && (first != series.first || begin != series.firstBegin)));
                        bool changed = false;
                        if (reset || capture == ChartCapture::following || outside) {
                            if (!series.window) {
                                series.window = std::make_unique<ScalarWindow>();
                                series.maxima = {};
                                series.ring = nullptr;
                            }
                            series.window->sync(ring, all, metric, adapter, reindex);
                            changed = series.update(ring, all, metric, adapter, width, nullptr);
                        }
                        if (select || changed)
                            series.window->select(visible, first, series.spans.view(), width);
                    }
                }
                if ((peakMetrics & bit) && metric != Metric::ramTotal && metric != Metric::vramTotal)
                    preparePeaks(series.peaks, ring, range, metric, adapter);
                else
                    series.peaks.reset();
            },
            ioSlot);
        if (!found && series.ring)
            series = {};
        if (isTemperature(metric) || metric == Metric::gpuResident) {
            const auto prior = metric == Metric::gpuResident
                                   ? history.latestGpuResident(gpuSlot)
                                   : history.latestTemperatureReading(metric, gpuSlot, ioSlot);
            // Hold the reading at the live edge without adding fabricated history or peaks.
            series.liveTail = std::isfinite(prior.value)
                                  ? std::optional<PlotSpan>{{prior.time, prior.until, prior.value}}
                                  : std::nullopt;
        }
    }
    metrics_ = metrics;
    peakMetrics_ = metrics & peakMetrics;
}

void HardwarePlot::refreshPinnedPeaks(const HardwareHistory& history, TimeRange range, std::size_t gpuSlot,
                                      std::size_t ioSlot) {
    for (unsigned m = 0; m < series_.size(); ++m) {
        const auto metric = static_cast<Metric>(m);
        auto& series = series_[m];
        if (!(peakMetrics_ & (1ull << m)) || !series.ring || metric == Metric::ramTotal || metric == Metric::vramTotal)
            continue;
        history.forMetric(
            metric, gpuSlot,
            [&](const auto& ring) {
                if (!series.peaks.settled(ring, range))
                    preparePeaks(series.peaks, ring, range, metric, series.slot);
            },
            ioSlot);
    }
}
} // namespace procglass
