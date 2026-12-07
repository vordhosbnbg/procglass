#include "app/HardwarePlot.hpp"
#include "app/FrameWork.hpp"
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

bool slidingStacks() {
    CpuStackHistory history(37);
    CpuStackPlot lowDetail, highDetail;
    Milliseconds time{};
    const auto matchesRebuild = [&](CpuStackPlot& plot, TimeRange range, int pixels) {
        CpuStackPlot fresh;
        fresh.prepare(history, range, pixels);
        plot.prepare(history, range, pixels);
        auto expected = fresh.parts()[0]; // A rebuild starts at physical slot zero.
        for (auto part : plot.parts()) {
            if (part.size() > expected.size())
                return false;
            for (const auto& span : part) {
                const auto& ref = expected.front();
                if (span.begin != ref.begin || span.end != ref.end || span.peak.serial != ref.peak.serial ||
                    span.peak.begin != ref.peak.begin || span.peak.end != ref.peak.end ||
                    span.peak.totalUnits != ref.peak.totalUnits)
                    return false;
                expected = expected.subspan(1);
            }
        }
        return expected.empty();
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
        if (i % 13 == 0 && !matchesRebuild(lowDetail, {time - 334ms, time - 19ms}, 5))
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
    plot.prepare(history, 1s, {0s, 1s}, 100, 0, 1, mask);
    if (plot.peak(Metric::diskRead) != 4096 || !plot.spans(Metric::diskWrite).empty())
        return false;
    plot.prepare(history, 1s, {0s, 1s}, 100, 0, 0, mask);
    if (plot.peak(Metric::diskRead) != 12)
        return false;
    plot.prepare(history, 1s, {0s, 1s}, 100, 0, UINT16_MAX, mask);
    return plot.spans(Metric::diskRead).empty();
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
        plot.prepare(h, 130ms, {0ms, 130ms}, pixels, 0, primaryIoDevice, mask, true);
        const auto& peaks = plot.recordedPeaks(Metric::diskRead);
        for (unsigned n = 0; n <= 3; ++n)
            if (peaks.entries(n).size() != n)
                return false;
        const auto p = peaks.entries();
        if (p[0].value != 9 || p[0].time != 40ms || p[1].time != 60ms || p[2].time != 10ms || p[2].value != 8)
            return false;
        plot.prepare(h, 130ms, {11ms, 39ms}, pixels, 0, primaryIoDevice, mask, true);
        if (!plot.recordedPeaks(Metric::diskRead).entries().empty())
            return false;
        plot.prepare(h, 130ms, {80ms, 130ms}, pixels, 0, primaryIoDevice, mask, true);
        const auto q = plot.recordedPeaks(Metric::diskRead).entries();
        if (q.size() != 2 || q.front().time != 90ms || q.back().time != 110ms)
            return false;
    }
    plot.prepare(h, 130ms, {80ms, 130ms}, 1, 0, primaryIoDevice, mask, false);
    return plot.recordedPeaks(Metric::diskRead).entries().empty();
}
int main() {
    if (!simultaneousPeaks() || !slidingStacks() || !clippedStackJoin() || !stackAppendWork() || !separateDevices() ||
        !recordedPeaks())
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
    plot.prepare(history, 80s, {0s, 80s}, 8);
    const auto disk = plot.spans(Metric::diskRead), stall = plot.spans(Metric::ioStall);
    if (disk.size() != 3 || disk[1].begin != 20s || disk[1].end != 30s || disk[1].peak != 64000000 ||
        disk[2].begin != 40s || stall.size() != 4 || stall[2].begin != 60s || stall[2].peak != .75 ||
        !plot.spans(Metric::cpuStall).empty())
        return 1;
    if (plot.peak(Metric::vramUsed) != 0 || plot.peak(Metric::vramTotal) != 2048 || plot.peak(Metric::gpuBusy) != 0 ||
        plot.spans(Metric::gpuBusy).size() != 2)
        return 1;
    plot.prepare(history, 80s, {0s, 80s}, 8, 1);
    const auto vram = plot.spans(Metric::vramUsed);
    if (vram.size() != 3 || vram[1].end != 42s || vram[2].begin != 43s || plot.peak(Metric::vramUsed) != 1234 ||
        plot.peak(Metric::vramTotal) != 8192)
        return 1;
    const auto gpu = plot.spans(Metric::gpuBusy);
    if (gpu.size() != 3 || gpu[1].end != 42s || gpu[2].begin != 43s || plot.peak(Metric::gpuBusy) != .75 ||
        plot.peak(Metric::diskRead) != 64000000)
        return 1;
    plot.prepare(history, 80s, {20s, 25s}, 100);
    auto zoomed = plot.spans(Metric::diskRead);
    if (zoomed.size() != 3 || zoomed[1].begin != 22s || zoomed[1].end != 23s || !history.at(22500ms) || history.at(35s))
        return 1;
    // Both endpoints of this pulse land between pixel columns as the live view slides.
    for (auto offset : {7ms, 19ms, 34ms}) {
        plot.prepare(history, 80s, {20s + offset, 25s + offset}, 100);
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
        plot.prepare(history, 80s, range, 600);
        for (const auto& span : plot.spans(Metric::diskRead))
            if (span.begin <= 35s && 35s < span.end)
                return 1;
        if (plot.peak(Metric::diskRead) != 64000000 || view.selection()->begin != 22s)
            return 1;
    }
}
