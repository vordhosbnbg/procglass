#include "app/HardwarePlot.hpp"
#include "app/ChartSlice.hpp"
#include "app/FrameWork.hpp"
#include <bit>
#include <chrono>
#include <cmath>

using namespace std::chrono_literals;
using namespace procglass;
bool simultaneousPeaks() {
    CpuStackHistory h(4);
    constexpr std::uint8_t a[]{200, 0}, b[]{0, 200}, c[]{100, 150};
    if (!h.append(0ms, 100ms, a) || !h.append(100ms, 200ms, b) || !h.append(300ms, 400ms, a) ||
        !h.append(400ms, 500ms, c))
        return false;
    CpuStackPlot plot;
    plot.prepare(h, {0ms, 1s}, 1);
    auto spans = plot.parts()[0];
    if (spans.size() != 2 || spans[0].end != 200ms || spans[1].begin != 300ms ||
        !std::ranges::equal(h.values(spans[0].peak), a) || !std::ranges::equal(h.values(spans[1].peak), c))
        return false;
    plot.prepare(h, {100ms, 200ms}, 400);
    return plot.parts()[0].size() == 1 && std::ranges::equal(h.values(plot.parts()[0].front().peak), b);
}

// Independent batch reference. Group only the observations intersecting this viewport.
std::vector<StackSpan> stackReference(const CpuStackHistory& history, TimeRange range, int pixels) {
    std::vector<StackSpan> groups;
    const auto bucket = std::max(1ms, (range.end - range.begin) / std::clamp(pixels, 1, 2048));
    for (auto part : history.intervals(range.begin, range.end)) {
        for (const auto& frame : part) {
            if (groups.empty() || groups.back().end != frame.begin || frame.end - frame.begin > bucket ||
                groups.back().begin / bucket != frame.begin / bucket) {
                groups.push_back({frame.begin, frame.end, frame});
                continue;
            }
            auto& tail = groups.back();
            tail.end = frame.end;
            if (frame.machineFraction() > tail.peak.machineFraction())
                tail.peak = frame;
        }
    }
    return groups;
}
bool stackMatchesBatch(const CpuStackHistory& history, const CpuStackPlot& plot, TimeRange range, int pixels) {
    const auto batch = stackReference(history, range, pixels);
    std::span<const StackSpan> expected{batch};
    for (auto part : plot.parts()) {
        for (const auto& span : part) {
            if (expected.empty())
                return false;
            const auto& ref = expected.front();
            if (span.begin != ref.begin || span.end != ref.end || span.peak.serial != ref.peak.serial ||
                span.peak.begin != ref.peak.begin || span.peak.end != ref.peak.end ||
                span.peak.totalUnits != ref.peak.totalUnits || span.peak.online != ref.peak.online ||
                span.peak.width != ref.peak.width)
                return false;
            expected = expected.subspan(1);
        }
    }
    const auto gpu = plot.groups();
    if (!expected.empty() || gpu.visibleCount != batch.size())
        return false;
    for (std::size_t i = 0; i < batch.size(); ++i) {
        const auto& group = i == 0 && gpu.left                       ? *gpu.left
                            : i + 1 == gpu.visibleCount && gpu.right ? *gpu.right
                                                                     : gpu.captured[gpu.visibleFrom + i];
        const auto& ref = batch[i];
        if (group.begin != ref.begin || group.end != ref.end || group.peak.serial != ref.peak.serial)
            return false;
        for (auto time : {ref.begin, ref.end - 1ms}) {
            const auto* hit = plot.at(time);
            if (!hit || hit->peak.serial != ref.peak.serial)
                return false;
        }
        if ((i + 1 == batch.size() || ref.end < batch[i + 1].begin) && plot.at(ref.end))
            return false;
    }
    return true;
}

bool slidingStacks() {
    CpuStackHistory history(37);
    CpuStackPlot lowDetail, highDetail;
    Milliseconds time{};
    const auto matchesRebuild = [&](CpuStackPlot& plot, TimeRange range, int pixels) {
        plot.prepare(history, range, pixels);
        return stackMatchesBatch(history, plot, range, pixels);
    };
    for (unsigned i = 0; i < 500; ++i) {
        if (i % 23 == 0)
            time += 29ms;
        auto end = time + (i % 17 == 0 ? 53ms : (1 + i % 7) * 3ms);
        const std::uint8_t row[]{static_cast<std::uint8_t>((i * 13) % 201), static_cast<std::uint8_t>((i * 3) % 29)};
        if (!history.append(time, end, row))
            return false;
        time = end;
        if (i % 4 == 0)
            history.discardBefore(time - 312ms);
        const auto range = TimeRange{time - 315ms, time};
        if (!matchesRebuild(lowDetail, range, 5) || !matchesRebuild(highDetail, range, 900))
            return false;
        FrameWork work;
        FrameWork::current = &work;
        bool matches = true;
        for (int j = 0; j < 5; ++j) {
            const auto back = Milliseconds{(i * 13 + j * 69) % 450};
            const TimeRange seek{range.begin - back, range.end - back};
            matches = matches && matchesRebuild(lowDetail, seek, 5) && matchesRebuild(highDetail, seek, 900);
        }
        FrameWork::current = nullptr;
        if (!matches || work.plotScans)
            return false;
    }
    // Independent histories may have the same serials and capture bounds.
    CpuStackHistory a(3), b(3);
    const std::uint8_t quiet[]{1}, busy[]{199};
    if (!a.append(0ms, 10ms, quiet) || !b.append(0ms, 10ms, busy))
        return false;
    highDetail.prepare(a, {0ms, 10ms}, 900);
    highDetail.prepare(b, {0ms, 10ms}, 900);
    return highDetail.parts()[0].front().peak.totalUnits == 199;
}

bool stackTiesAndSkippedCapture() {
    // All four measurements have the same normalized load. Their different online masks,
    // widths and CPU identities make choosing a later tied measurement observable.
    constexpr auto off = CpuStackHistory::offline;
    const std::uint8_t a[]{200, 0}, b[]{off, 100, 100}, c[]{100}, d[]{0, 0, 200, 200};
    const std::array<std::span<const std::uint8_t>, 4> rows{a, b, c, d};
    CpuStackHistory history(19);
    CpuStackPlot plot;
    const auto epoch = Milliseconds{1LL << 32};
    for (int i = 0; i < 110; ++i) {
        const auto begin = epoch + i * 7ms;
        if (!history.append(begin, begin + 7ms, rows[i % rows.size()]))
            return false;
        // A slow reader can miss the whole ring. Otherwise trim a fraction of the oldest frame.
        if (i > 30 && i < 63)
            continue;
        if (i % 7 == 0)
            history.discardBefore(begin - 115ms);
        for (int pixels : {1, 3, 900}) {
            for (int offset : {-130, -40, 0, 5, 28}) {
                const auto end = begin + Milliseconds{offset};
                const TimeRange range{end - 56ms, end};
                plot.prepare(history, range, pixels, (i + offset) % 4 != 0);
                if (!stackMatchesBatch(history, plot, range, pixels))
                    return false;
            }
        }
    }
    history.discardBefore(epoch + 1h);
    plot.prepare(history, {epoch, epoch + 1s}, 2);
    return std::ranges::all_of(plot.parts(), [](auto part) { return part.empty(); });
}

bool stackRawResolution() {
    CpuStackHistory history(64);
    CpuStackPlot plot;
    const std::uint8_t row[]{100, 40};
    for (int i = 0; i < 50; ++i)
        if (!history.append(i * 100ms, (i + 1) * 100ms, row))
            return false;
    history.discardBefore(97ms);
    plot.prepare(history, {0ms, 5s}, 60);
    FrameWork work;
    FrameWork::current = &work;
    bool matches = true;
    for (int pixels = 58; pixels < 145; ++pixels) {
        const TimeRange range{51ms, 5s};
        plot.prepare(history, range, pixels);
        matches = matches && stackMatchesBatch(history, plot, range, pixels);
    }
    FrameWork::current = nullptr;
    if (!matches || work.plotScans)
        return false;
    // The newly arriving short measurements can now merge at the coarse resolution.
    if (!history.append(5s, 5005ms, row) || !history.append(5005ms, 5010ms, row))
        return false;
    const TimeRange range{56ms, 5010ms};
    plot.prepare(history, range, 63);
    return stackMatchesBatch(history, plot, range, 63);
}

bool clippedStackJoin() {
    for (auto secondEnd : {150ms, 250ms}) {
        CpuStackHistory history(3);
        const std::uint8_t row[]{100};
        if (!history.append(0ms, 130ms, row) || !history.append(130ms, secondEnd, row))
            return false;
        CpuStackPlot plot;
        plot.prepare(history, {0ms, 1s}, 10);
        history.discardBefore(101ms);
        plot.prepare(history, {0ms, 1s}, 10);
        const auto parts = plot.parts();
        const bool joined = secondEnd == 150ms;
        if (parts[0].size() + parts[1].size() != (joined ? 1u : 2u) || parts[0].front().begin != 101ms ||
            parts[0].front().end != (joined ? secondEnd : 130ms) || parts[0].front().peak.begin != 101ms)
            return false;
    }
    return true;
}

bool stackAppendWork() {
    CpuStackHistory history(64);
    CpuStackPlot plot;
    const std::uint8_t row[]{100};
    for (int i = 0; i < 80; ++i) {
        const auto end = (i + 1) * 100ms;
        if (!history.append(end - 100ms, end, row))
            return false;
        FrameWork work;
        FrameWork::current = &work;
        plot.prepare(history, {end - 3s, end}, 90);
        FrameWork::current = nullptr;
        if (work.plotScans != (i == 0 ? 1u : 0u))
            return false;
    }
    return true;
}

bool separateDevices() {
    HardwareHistory history(3);
    history.setPrimaryIoDevices(0, 0);
    HardwareInterval sample{0s, 1s, {}};
    sample.measured[Metric::diskRead] = 12;
    if (!history.append(sample))
        return false;
    history.appendIo(Resource::disk, 1, {0s, 1s, 4096, 128});
    HardwarePlot plot;
    const auto mask = 1u << static_cast<unsigned>(Metric::diskRead);
    plot.prepare(history, {0s, 1s}, 100, 0, 1, mask);
    if (plot.peak(Metric::diskRead) != 4096 || !plot.spans(Metric::diskWrite).empty())
        return false;
    plot.prepare(history, {0s, 1s}, 100, 0, 0, mask);
    if (plot.peak(Metric::diskRead) != 12)
        return false;
    plot.prepare(history, {0s, 1s}, 100, 0, UINT16_MAX, mask);
    return plot.spans(Metric::diskRead).empty();
}
// Independent batch reference for scalar geometry, including the final equal-height join.
std::vector<PlotSpan> referenceSpans(const HardwareHistory& history, TimeRange range, int pixels, Metric metric,
                                     std::size_t gpu, std::size_t io, Milliseconds explicitWidth = 0ms) {
    std::vector<PlotSpan> buckets, joined;
    const auto width =
        explicitWidth.count() ? explicitWidth : std::max(1ms, (range.end - range.begin) / std::clamp(pixels, 1, 2048));
    history.forMetric(
        metric, gpu,
        [&](const auto& ring) {
            for (auto part : ring.intervals())
                for (const auto& item : part) {
                    const auto value = item.value(metric, gpu);
                    if (item.end <= range.begin || item.begin >= range.end || !std::isfinite(value))
                        continue;
                    if (!buckets.empty() && buckets.back().end == item.begin && item.end - item.begin <= width &&
                        buckets.back().begin / width == item.begin / width) {
                        buckets.back().end = item.end;
                        buckets.back().peak = std::max(buckets.back().peak, value);
                    } else
                        buckets.push_back({item.begin, item.end, value});
                }
        },
        io);
    for (auto span : buckets) {
        if (!joined.empty() && joined.back().end == span.begin && joined.back().peak == span.peak)
            joined.back().end = span.end;
        else
            joined.push_back(span);
    }
    return joined;
}

// Apply just the published slot changes to a smaller mirror ring. Compare every live
// instance, including its incoming join, with the independent batch reconstruction.
struct ChartMirror {
    std::array<ChartInstance, 64> slots{};
    bool apply(ChartSpans& spans, std::span<const PlotSpan> expected, std::uint64_t owner) {
        const auto all = spans.range();
        const auto parts = spans.view();
        if (all.end - all.begin != static_cast<ChartSpans::Slot>(expected.size()))
            return false;
        for (auto changed : spans.changes(owner)) {
            if (changed.begin < all.begin || changed.end > all.end || changed.begin > changed.end)
                return false;
            for (auto i = changed.begin; i < changed.end; ++i)
                slots[static_cast<std::size_t>(i) % slots.size()] = chartInstance(parts, i - all.begin);
        }
        spans.uploaded(owner);
        for (std::size_t i = 0; i < expected.size(); ++i) {
            auto got = slots[(static_cast<std::size_t>(all.begin) + i) % slots.size()];
            const auto& span = expected[i];
            const float previous =
                i && expected[i - 1].end == span.begin ? static_cast<float>(expected[i - 1].peak) : -1.f;
            if (!i)
                got.previous = -1.f; // The draw suppresses the leading join after an eviction.
            if (got != ChartInstance{static_cast<std::uint32_t>(span.begin.count()),
                                     static_cast<std::uint32_t>(span.end.count()), static_cast<float>(span.peak),
                                     previous})
                return false;
        }
        for (auto clean : spans.changes(owner))
            if (clean.begin != clean.end)
                return false;
        return true;
    }
};

bool matchesSlice(const ChartSpans& captured, ChartView visible, TimeRange range) {
    const auto slice = ChartSlice::select(captured, visible, range);
    if (!slice || visible.size() != slice->count)
        return false;
    const auto all = captured.view();
    for (unsigned i = 0; i < slice->count; ++i) {
        ChartInstance actual;
        if (slice->hasEdges && (slice->count <= 4 || i < 2))
            actual = slice->edges[i];
        else if (slice->hasEdges && i + 2 >= slice->count)
            actual = slice->edges[4 - (slice->count - i)];
        else {
            const auto idx = slice->first - captured.range().begin + i;
            if (idx < 0 || static_cast<std::size_t>(idx) >= all.size())
                return false;
            actual = chartInstance(all, idx);
            if (slice->hasEdges && i == 2)
                actual.previous = actual.begin == slice->edges[1].end ? slice->edges[1].value : -1.f;
        }
        if (!i)
            actual.previous = -1.f;
        const auto expected = chartInstance(visible, i);
        const auto clipped = [&](std::uint32_t t) {
            return std::clamp(std::bit_cast<std::int32_t>(t - static_cast<std::uint32_t>(range.begin.count())), 0,
                              static_cast<int>((range.end - range.begin).count()));
        };
        if (clipped(actual.begin) != clipped(expected.begin) || clipped(actual.end) != clipped(expected.end) ||
            actual.value != expected.value || actual.previous != expected.previous)
            return false;
    }
    return true;
}

bool matchesReference(HardwarePlot& plot, Metric metric, TimeRange range, std::span<const PlotSpan> expected) {
    const auto visible = plot.spans(metric);
    if (expected.size() != visible.size() || !matchesSlice(plot.capturedSpans(metric), visible, range))
        return false;
    double peak = noReading;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& span = expected[i];
        if (span.begin != visible[i].begin || span.end != visible[i].end || span.peak != visible[i].peak)
            return false;
        peak = std::fmax(peak, span.peak);
    }
    return plot.peak(metric) == peak || (std::isnan(peak) && std::isnan(plot.peak(metric)));
}

bool slidingScalarSpans() {
    HardwareHistory history(47);
    std::array<HardwarePlot, 4> plots;
    std::array<std::array<ChartMirror, 4>, 4> mirrors;
    const std::array widths{1, 5, 30, 900};
    const std::array metrics{Metric::cpu, Metric::diskRead, Metric::gpuBusy, Metric::vramUsed};
    std::uint32_t mask = 0;
    for (auto metric : metrics)
        mask |= 1u << static_cast<unsigned>(metric);
    Milliseconds time{};
    for (int i = 0; i < 650; ++i) {
        if (i % 43 == 0)
            time += 31ms;
        auto end = time + (i % 17 == 0 ? 111ms : (1 + i % 9) * 3ms);
        HardwareInterval in{time, end, {}};
        in.measured[Metric::cpu] = i % 17 < 3 ? noReading : double((i / 3) % 5);
        in.measured[Metric::diskRead] = double((i / 51) % 2);
        in.gpu.percent[0] = (i % 11) * 9;
        in.gpu.percent[1] = i % 13 == 0 ? GpuPercentages::missing : (i % 7) * 7;
        if (!history.append(in))
            return false;
        if (i % 4)
            history.appendIo(Resource::disk, 0, {time, end, double(i % 5), double(i % 3)});
        if (i % 7)
            history.observeVram(1, time, end, {unsigned(i % 19), 2048}, {unsigned((i + 1) % 19), 2048});
        if (i % 3)
            history.observeVram(0, time, end, {unsigned(i / 17), 1024}, {unsigned((i + 1) / 17), 1024});
        time = end;
        if (i % 5 == 0)
            history.discardBefore(time - 473ms);
        for (std::size_t k = 0; k < plots.size(); ++k) {
            const auto back = i % 49 == 0 ? 133ms : i % 5 * 7ms;
            const auto range = TimeRange{time - back - 480ms, time - back};
            const std::size_t gpu = (i / 27) % 2, io = i % 87 < 42 ? primaryIoDevice : 0;
            auto& plot = plots[k];
            plot.prepare(history, range, widths[k], gpu, io, mask, 0, ChartCapture::following);
            for (auto metric : metrics) {
                auto reference = referenceSpans(history, range, widths[k], metric, gpu, io);
                const auto m = static_cast<std::size_t>(std::ranges::find(metrics, metric) - metrics.begin());
                if (i % 9 != 4) {
                    const auto width = std::max(1ms, (range.end - range.begin) / widths[k]);
                    // Use the same bucket width over the entire capture, independent of the viewport.
                    const auto full = referenceSpans(history, {0ms, time + 1ms}, widths[k], metric, gpu, io, width);
                    if (!mirrors[k][m].apply(plot.capturedSpans(metric), full, 1 + i / 73))
                        return false;
                }
                if (!matchesReference(plot, metric, range, reference))
                    return false;
            }
        }
    }
    // Replacement streams can reuse the same timestamps, selected slot, latest and storage address.
    HardwareHistory capture(4);
    HardwarePlot reused;
    const auto replace = [&](double value) {
        capture = HardwareHistory(4);
        HardwareInterval in{0ms, 100ms, {}};
        in.measured[Metric::cpu] = value;
        return capture.append(in);
    };
    for (double value : {.2, .9}) {
        if (!replace(value))
            return false;
        reused.prepare(capture, {0ms, 100ms}, 90, 0, primaryIoDevice, 1);
        if (reused.peak(Metric::cpu) != value)
            return false;
    }
    return true;
}

bool bidirectionalScalarNavigation() {
    // At coarse detail several consecutive buckets share a maximum. Clipping both
    // ends can produce different edge heights even inside a single resident span.
    HardwareHistory history(193);
    const auto epoch = Milliseconds{4294967296LL - 1500};
    auto time = epoch;
    auto append = [&](int i) {
        if (i % 95 == 0)
            time += 199ms;
        const auto end = time + (i % 29 == 0 ? 77ms : 3ms);
        HardwareInterval in{time, end, {}};
        in.measured[Metric::cpu] = i % 53 == 0 ? noReading : i % 5 == 0 ? 1. : .25;
        in.measured[Metric::ramTotal] = (i / 9) % 4;
        time = end;
        return history.append(in);
    };
    for (int i = 0; i < 250; ++i)
        if (!append(i))
            return false;
    const auto until = time;
    const std::array metrics{Metric::cpu, Metric::ramTotal};
    const auto mask = (1u << static_cast<unsigned>(metrics[0])) | (1u << static_cast<unsigned>(metrics[1]));
    HardwarePlot plot;
    for (int pixels : {900, 3, 1, 13}) {
        for (int i = 0; i < 385; ++i) {
            // Visit disjoint windows in both directions. A later publication stays
            // outside the pin, including during moves after the publication.
            if (i == 30 && pixels == 3 && !append(250))
                return false;
            const auto start = until - 1300ms + Milliseconds{(i * 197) % 1181};
            const TimeRange range{start, start + 113ms};
            const auto mode = i == 0 ? ChartCapture::following : ChartCapture::pinned;
            FrameWork work;
            FrameWork::current = &work;
            plot.prepare(history, range, pixels, 0, primaryIoDevice, mask, 0, mode);
            FrameWork::current = nullptr;
            if (i && (work.scalarReadings || work.plotScans))
                return false;
            for (auto metric : metrics) {
                auto& captured = plot.capturedSpans(metric);
                for (auto change : captured.changes(123))
                    if (i && change.begin != change.end)
                        return false;
                captured.uploaded(123);
                const auto expected = referenceSpans(history, range, pixels, metric, 0, primaryIoDevice);
                if (!matchesReference(plot, metric, range, expected))
                    return false;
            }
        }
        // Switching to the fallback painter must invalidate the previous captured range.
        const TimeRange latest{until - 100ms, time};
        for (auto mode : {ChartCapture::pinned, ChartCapture::visible}) {
            plot.prepare(history, latest, pixels, 0, primaryIoDevice, mask, 0, mode);
            for (auto metric : metrics)
                if (!matchesReference(plot, metric, latest,
                                      referenceSpans(history, latest, pixels, metric, 0, primaryIoDevice)))
                    return false;
        }
    }
    return true;
}

bool scalarRawResolution() {
    HardwareHistory source(96), published(96);
    HardwarePlot plot;
    constexpr auto metric = Metric::cpu;
    constexpr auto mask = 1u << static_cast<unsigned>(metric);
    auto time = 0ms;
    const auto append = [&](Milliseconds duration, double value) {
        HardwareInterval interval{time, time + duration, {}};
        interval.measured[metric] = value;
        time += duration;
        return source.append(interval);
    };
    if (!append(2ms, .5))
        return false;
    for (int i = 0; i < 80; ++i)
        if (!append(100ms, (i % 7) * .1))
            return false;
    published = source;
    const auto check = [&](Milliseconds duration, bool expectReuse) {
        const TimeRange range{time - duration, time};
        constexpr int pixels = 100;
        FrameWork work;
        FrameWork::current = &work;
        plot.prepare(published, range, pixels, 0, primaryIoDevice, mask, 0, ChartCapture::pinned);
        FrameWork::current = nullptr;
        auto& spans = plot.capturedSpans(metric);
        for (auto change : spans.changes(123))
            if (expectReuse && change.begin != change.end)
                return false;
        spans.uploaded(123);
        const auto expected = referenceSpans(published, range, pixels, metric, 0, primaryIoDevice);
        return matchesReference(plot, metric, range, expected) &&
               (!expectReuse || (!work.plotScans && !work.scalarReadings));
    };
    if (!check(7131ms, false) || !check(2537ms, true) || !check(6173ms, true))
        return false;
    // Clip the first full-length reading. It still cannot join a predecessor.
    source.discardBefore(95ms);
    published = source;
    if (!check(8000ms, false) || !check(3511ms, true))
        return false;
    // Later short observations really can share a bucket, even in a previously raw view.
    for (int i = 0; i < 30; ++i)
        if (!append(4ms, (i % 3) * .2))
            return false;
    published = source;
    return check(3511ms, false) && check(7131ms, false);
}

bool scalarAppendWork() {
    HardwareHistory history(64);
    HardwarePlot plot;
    for (int i = 0; i < 128; ++i) {
        const auto end = (i + 1) * 100ms;
        HardwareInterval in{end - 100ms, end, {}};
        in.measured[Metric::cpu] = i % 31;
        if (!history.append(in))
            return false;
        FrameWork work;
        FrameWork::current = &work;
        plot.prepare(history, {end - 3s, end}, 90, 0, primaryIoDevice, 1, 1);
        FrameWork::current = nullptr;
        if (work.scalarReadings != 1 || work.peakReadings != 1 || work.plotScans != (i == 0 ? 2u : 0u))
            return false;
        auto& spans = plot.capturedSpans(Metric::cpu);
        std::size_t uploaded = 0;
        for (auto r : spans.changes(1))
            uploaded += r.end - r.begin;
        if (uploaded != 1)
            return false;
        spans.uploaded(1);
        FrameWork motion;
        FrameWork::current = &motion;
        plot.prepare(history, {end - 3s + 1ms, end + 1ms}, 90, 0, primaryIoDevice, 1, 1);
        FrameWork::current = nullptr;
        for (auto r : spans.changes(1))
            if (r.begin != r.end)
                return false;
        if (motion.scalarReadings || motion.peakReadings || motion.plotScans)
            return false;
    }
    return true;
}

bool preloadedMotion() {
    HardwareHistory history(64);
    HardwarePlot plot;
    const auto epoch = Milliseconds{4294967296LL - 12000};
    for (int i = 1; i <= 4700; ++i) {
        const auto end = epoch + i * 100ms;
        HardwareInterval in{end - 100ms, end, {}};
        in.measured[Metric::cpu] = i % 23 == 0 ? noReading : double(i % 31);
        if (!history.append(in))
            return false;
        for (int ms = 0; ms < 100; ms += 9) {
            TimeRange range{end - 3100ms + Milliseconds{ms}, end - 100ms + Milliseconds{ms}};
            FrameWork work;
            FrameWork::current = &work;
            plot.prepare(history, range, 900, 0, primaryIoDevice, 1, 0, ChartCapture::following);
            FrameWork::current = nullptr;
            auto& captured = plot.capturedSpans(Metric::cpu);
            if (i > 1 && ms && work.plotScans)
                return false;
            for (auto r : captured.changes(123))
                if (ms && r.begin != r.end)
                    return false;
            if (!matchesSlice(captured, plot.spans(Metric::cpu), range))
                return false;
            captured.uploaded(123);
        }
    }
    // A stationary pin near the end of capture has no dependency on later tail samples.
    const auto end = epoch + 470s;
    const TimeRange pin{end - 2s, end - 1s};
    for (int n = 0; n < 10; ++n) {
        HardwareInterval in{end + n * 100ms, end + (n + 1) * 100ms, {}};
        in.measured[Metric::cpu] = .95;
        if (!history.append(in))
            return false;
        plot.prepare(history, pin, 900, 0, primaryIoDevice, 1, 0, ChartCapture::pinned);
        auto& captured = plot.capturedSpans(Metric::cpu);
        for (auto r : captured.changes(123))
            if (n && r.begin != r.end)
                return false;
        captured.uploaded(123);
    }
    return true;
}

bool indexedPeaks() {
    HardwareHistory history(193);
    HardwarePlot plot;
    constexpr auto mask =
        (1u << static_cast<unsigned>(Metric::usedRam)) | (1u << static_cast<unsigned>(Metric::gpuBusy));
    Milliseconds time{};
    const auto compare = [&](TimeRange range, unsigned adapter) {
        plot.prepare(history, range, 90, adapter, primaryIoDevice, mask, mask);
        for (auto metric : {Metric::usedRam, Metric::gpuBusy}) {
            ChartPeaks reference;
            PeakFinder finder(range, reference, static_cast<unsigned>(metric));
            for (auto part : history.intervals())
                for (auto& item : part) {
                    const auto value = item.value(metric, adapter), endpoint = item.endValue(metric, adapter);
                    finder.observe(item.begin, item.end, value);
                    if (std::isfinite(value) && std::isfinite(endpoint) && endpoint != value)
                        finder.observe(item.end, item.end, endpoint);
                }
            finder.finish();
            auto expected = reference.entries(), actual = plot.recordedPeaks(metric).entries();
            if (expected.size() != actual.size())
                return false;
            for (unsigned j = 0; j < expected.size(); ++j)
                if (expected[j].time != actual[j].time || expected[j].value != actual[j].value ||
                    expected[j].score != actual[j].score || expected[j].series != actual[j].series)
                    return false;
        }
        return true;
    };
    for (unsigned i = 0; i < 950; ++i) {
        if (i % 37 == 0)
            time += 19ms;
        HardwareInterval in{time, time + 7ms, {}};
        in.measured[Metric::usedRam] = i % 29 == 0 ? noReading : (i % 71 < 28 ? 48. : (i * 37) % 109);
        in.usedRamAtEnd = i % 3 == 0 ? (i * 11) % 37 : in.measured[Metric::usedRam];
        in.gpu.percent[0] = i % 23 == 0 ? GpuPercentages::missing : (i / 4) % 11;
        in.gpu.percent[1] = (i * 13) % 101;
        if (!history.append(in))
            return false;
        time = in.end;
        if (i % 6 == 0)
            history.discardBefore(time - 1271ms);
        const auto adapter = (i / 79) % 2;
        if (!compare({time - 1249ms, time + 1ms}, adapter) || !compare({time - 1079ms, time - 233ms}, adapter) ||
            !compare({time - 1100ms + (i % 127) * 7ms, time - 1100ms + (i % 127) * 7ms + 11ms}, adapter))
            return false;
    }
    history.discardBefore(time + 1ms);
    return compare({0ms, time + 1ms}, 1);
}

bool settledPinnedPeaks() {
    // At every iteration the observations inside the pin stay fixed. New neighbours
    // and clipped or evicted predecessors may still alter the first or last summit.
    constexpr auto mask =
        (1u << static_cast<unsigned>(Metric::usedRam)) | (1u << static_cast<unsigned>(Metric::gpuBusy));
    for (unsigned seed = 0; seed < 24; ++seed) {
        HardwareHistory history(64);
        HardwarePlot pinned, full;
        const auto append = [&](unsigned i) {
            HardwareInterval item{i * 10ms, (i + 1) * 10ms, {}};
            const auto v = (i + seed) % 17;
            item.measured[Metric::usedRam] = v < 6 ? 8. : v == 6 ? noReading : (i * 3 + seed) % 11;
            item.usedRamAtEnd = (i + seed) % 9 ? item.measured[Metric::usedRam] : 19.;
            item.gpu.percent[0] = v < 10 ? 13 : v == 10 ? GpuPercentages::missing : (i * 7) % 100;
            return history.append(item);
        };
        for (unsigned i = 0; i < 100; ++i)
            if (!append(i))
                return false;
        const TimeRange range{(74 + seed % 8) * 10ms, (100 - seed % 9) * 10ms};
        pinned.prepare(history, range, 90, 0, primaryIoDevice, mask, mask, ChartCapture::pinned);
        for (unsigned i = 100; i < 134; ++i) {
            if (!append(i))
                return false;
            history.discardBefore((i - 63) * 10ms + 3ms);
            full.prepare(history, range, 90, 0, primaryIoDevice, mask, mask);
            pinned.refreshPinnedPeaks(history, range, 0, primaryIoDevice);
            for (const auto metric : {Metric::usedRam, Metric::gpuBusy})
                if (!std::ranges::equal(pinned.recordedPeaks(metric).entries(), full.recordedPeaks(metric).entries()))
                    return false;
        }
    }
    return true;
}

bool pinnedPeakAtLiveEdge() {
    HardwareHistory history(6);
    HardwarePlot plot;
    for (unsigned i = 0; const auto level : {1., 7., 7., 9., 2., 1.}) {
        HardwareInterval in{i * 100ms, (i + 1) * 100ms, {}};
        in.measured[Metric::cpu] = level;
        if (!history.append(in))
            return false;
        plot.prepare(history, {100ms, 250ms}, 90, 0, primaryIoDevice, 1, 1);
        const auto labels = plot.recordedPeaks(Metric::cpu).entries();
        if (i == 1 || i == 2) {
            if (labels.size() != 1 || labels[0].time != 100ms || labels[0].value != 7.)
                return false;
        } else if (!labels.empty())
            return false;
        ++i;
    }
    return true;
}

bool recordedPeaks() {
    HardwareHistory h(32);
    constexpr double levels[]{1, 8, 8, 2, 9, 1, 9, 1, noReading, 7, 2, 4, 0};
    const auto mask = 1u << static_cast<unsigned>(Metric::diskRead);
    for (unsigned i = 0; i < std::size(levels); ++i) {
        HardwareInterval interval{i * 10ms, (i + 1) * 10ms, {}};
        interval.measured[Metric::diskRead] = levels[i];
        if (!h.append(interval))
            return false;
    }
    HardwarePlot plot;
    for (int pixels : {1, 800}) {
        plot.prepare(h, {0ms, 130ms}, pixels, 0, primaryIoDevice, mask, mask);
        const auto& peaks = plot.recordedPeaks(Metric::diskRead);
        for (unsigned n = 0; n <= 3; ++n)
            if (peaks.entries(n).size() != n)
                return false;
        const auto p = peaks.entries();
        if (p[0].value != 9 || p[0].time != 40ms || p[1].time != 60ms || p[2].time != 10ms || p[2].value != 8)
            return false;
        plot.prepare(h, {11ms, 39ms}, pixels, 0, primaryIoDevice, mask, mask);
        if (!plot.recordedPeaks(Metric::diskRead).entries().empty())
            return false;
        plot.prepare(h, {80ms, 130ms}, pixels, 0, primaryIoDevice, mask, mask);
        const auto q = plot.recordedPeaks(Metric::diskRead).entries();
        if (q.size() != 2 || q.front().time != 90ms || q.back().time != 110ms)
            return false;
    }
    plot.prepare(h, {80ms, 130ms}, 1, 0, primaryIoDevice, mask, 0);
    return plot.recordedPeaks(Metric::diskRead).entries().empty();
}
bool thermalPeaks() {
    HardwareHistory history(8);
    const auto at = [](float cpu) {
        Temperatures values;
        values.cpu = cpu;
        return values;
    };
    history.observeTemperatures(at(40), {0s, 2s, false}, {});
    history.observeTemperatures(at(82), {1s, 3s, true}, {});
    history.observeTemperatures(at(48), {2s, 4s, true}, {});
    history.observeTemperatures(at(47), {3s, 5s, true}, {});
    for (auto [start, value] : {std::pair{0s, .1}, std::pair{1s, .9}, std::pair{2s, .2}}) {
        HardwareInterval interval{start, start + 1s, {}};
        interval.measured[Metric::cpu] = value;
        if (!history.append(interval))
            return false;
    }
    HardwarePlot plot;
    constexpr auto metric = Metric::cpuTemperature;
    constexpr auto thermal = 1u << static_cast<unsigned>(metric);
    constexpr auto activity = 1u << static_cast<unsigned>(Metric::cpu);
    const TimeRange range{0s, 3s};
    plot.prepare(history, range, 2, UINT16_MAX, primaryIoDevice, thermal | activity, thermal, ChartCapture::following);
    const auto peaks = plot.recordedPeaks(metric).entries();
    if (peaks.size() != 1 || peaks[0].value != 82 || peaks[0].time != 1s ||
        !plot.recordedPeaks(Metric::cpu).entries().empty())
        return false;
    plot.prepare(history, range, 2, UINT16_MAX, primaryIoDevice, thermal | activity, activity, ChartCapture::pinned);
    plot.refreshPinnedPeaks(history, range, UINT16_MAX, primaryIoDevice);
    return plot.recordedPeaks(metric).entries().empty() && !plot.spans(metric).empty() &&
           plot.recordedPeaks(Metric::cpu).entries().size() == 1;
}

bool liveTemperatureTail() {
    HardwareHistory history(300);
    history.setPrimaryIoDevices(0, primaryIoDevice);
    HardwarePlot plot;
    constexpr auto metric = Metric::diskTemperature;
    constexpr auto mask = 1u << static_cast<unsigned>(metric);
    const auto observe = [&](Milliseconds time, float temperature, bool continuous) {
        Temperatures sample;
        sample.disks[0] = temperature;
        const GaugeTiming timing{time, time + 2s, continuous};
        history.observeTemperatures(sample, timing, timing);
    };
    const auto prepare = [&](TimeRange range) {
        plot.prepare(history, range, 600, 0, 0, mask, mask, ChartCapture::following);
    };
    observe(0s, 45, false);
    const TimeRange startup{0ms, 900ms};
    prepare(startup);
    if (!plot.spans(metric).empty() || plot.spans(metric, startup).size() != 1 ||
        plot.spans(metric, startup)[0].peak != 45)
        return false;
    for (int i = 1; i < 7; ++i)
        observe(i * 1s, 45 + i, true);
    const TimeRange live{0s, 6500ms};
    prepare(live);
    const auto spans = plot.spans(metric, live);
    if (spans.size() != 7 || spans[5].end != 6s || spans[6].begin != 6s || spans[6].end <= live.end ||
        spans[6].peak != 51 || std::isfinite(history.valueAt(metric, 6200ms, 0, 0)))
        return false;
    const auto slice = ChartSlice::select(plot.capturedSpans(metric), spans, live);
    if (!slice || !slice->hasEdges || slice->edges.back() != chartInstance(spans, 6) ||
        slice->edges.back().previous != 50)
        return false;
    observe(7s, noReading, true);
    const TimeRange missing{0s, 7500ms};
    prepare(missing);
    const auto after = plot.spans(metric, missing);
    return after.size() == 7 && after[6].end == 6001ms;
}

bool residentMemoryPlot() {
    HardwareHistory history(4);
    HardwarePlot plot;
    constexpr auto metric = Metric::gpuResident;
    constexpr auto mask = 1ull << static_cast<unsigned>(metric);
    const TimeRange range{0ms, 5s};
    history.observeGpuResident(1, 1000, {1s, 5s, false});
    plot.prepare(history, range, 600, 1, primaryIoDevice, mask, mask, ChartCapture::following);
    if (!plot.spans(metric).empty() || plot.spans(metric, range).size() != 1)
        return false;
    history.observeGpuResident(1, 2000, {3s, 7s, true});
    plot.prepare(history, range, 600, 1, primaryIoDevice, mask, mask, ChartCapture::following);
    const auto live = plot.spans(metric, range);
    if (live.size() != 2 || live[0].peak != 1000 || live[1].peak != 2000 || plot.peak(metric) != 1000)
        return false;
    plot.prepare(history, range, 600, 0, primaryIoDevice, mask, mask, ChartCapture::pinned);
    return plot.spans(metric, range).empty();
}

int main() {
    if (!residentMemoryPlot())
        return 1;
    if (!thermalPeaks() || !liveTemperatureTail())
        return 1;
    if (!bidirectionalScalarNavigation() || !preloadedMotion() || !scalarRawResolution())
        return 1;
    if (!simultaneousPeaks() || !slidingStacks() || !stackTiesAndSkippedCapture() || !stackRawResolution() ||
        !clippedStackJoin() || !stackAppendWork() || !separateDevices() || !recordedPeaks() || !slidingScalarSpans() ||
        !scalarAppendWork() || !indexedPeaks() || !pinnedPeakAtLiveEdge() || !settledPinnedPeaks())
        return 1;
    HardwareHistory history(300);
    for (int i = 0; i < 80; ++i) {
        if (i >= 30 && i < 40)
            continue;
        HardwareInterval interval{i * 1s, (i + 1) * 1s, {}};
        interval.measured[Metric::diskRead] = i == 22 ? 64000000 : 1000000;
        interval.gpu.percent[0] = 0;
        interval.gpu.percent[1] = i == 42 ? GpuPercentages::missing : 75;
        interval.measured[Metric::ioStall] = i == 66 ? .75 : .01;
        const VramReading a{0, 2048}, b{i == 42 ? VramReading::missing : 1234u, 8192};
        history.observeVram(0, interval.begin, interval.end, a, a);
        history.observeVram(1, interval.begin, interval.end, b, b);
        if (!history.append(interval))
            return 1;
    }
    HardwarePlot plot;
    plot.prepare(history, {0s, 80s}, 8);
    const auto disk = plot.spans(Metric::diskRead), stall = plot.spans(Metric::ioStall);
    if (disk.size() != 3 || disk[1].begin != 20s || disk[1].end != 30s || disk[1].peak != 64000000 ||
        disk[2].begin != 40s || stall.size() != 4 || stall[2].begin != 60s || stall[2].peak != .75 ||
        !plot.spans(Metric::cpuStall).empty())
        return 1;
    if (plot.peak(Metric::vramUsed) != 0 || plot.peak(Metric::vramTotal) != 2048 || plot.peak(Metric::gpuBusy) != 0 ||
        plot.spans(Metric::gpuBusy).size() != 2)
        return 1;
    plot.prepare(history, {0s, 80s}, 8, 1);
    const auto vram = plot.spans(Metric::vramUsed);
    if (vram.size() != 3 || vram[1].end != 42s || vram[2].begin != 43s || plot.peak(Metric::vramUsed) != 1234 ||
        plot.peak(Metric::vramTotal) != 8192)
        return 1;
    const auto gpu = plot.spans(Metric::gpuBusy);
    if (gpu.size() != 3 || gpu[1].end != 42s || gpu[2].begin != 43s || plot.peak(Metric::gpuBusy) != .75 ||
        plot.peak(Metric::diskRead) != 64000000)
        return 1;
    plot.prepare(history, {20s, 25s}, 100);
    auto zoomed = plot.spans(Metric::diskRead);
    if (zoomed.size() != 3 || zoomed[1].begin != 22s || zoomed[1].end != 23s || !history.at(22500ms) || history.at(35s))
        return 1;
    // Both endpoints of this pulse land between pixel columns as the live view slides.
    for (auto offset : {7ms, 19ms, 34ms}) {
        plot.prepare(history, {20s + offset, 25s + offset}, 100);
        const auto spans = plot.spans(Metric::diskRead);
        if (spans.size() != 3 || spans[1].begin != 22s || spans[1].end != 23s)
            return 1;
    }
    TimelineView view;
    view.pin(22s, 45s);
    view.zoomByWheel(1.5, .25, 80s, 0ms, 1, true);
    for (double now : {1., 1.04, 1.09, 1.17}) {
        view.advanceZoom(80s, 0ms, now, true);
        const auto range = view.visibleRange(80s, 0ms);
        plot.prepare(history, range, 600);
        for (auto part : plot.spans(Metric::diskRead).parts)
            for (const auto& span : part)
                if (span.begin <= 35s && 35s < span.end)
                    return 1;
        if (plot.peak(Metric::diskRead) != 64000000 || view.selection()->begin != 22s)
            return 1;
    }
}
