#include "AllocationCounter.hpp"
#include "app/TrayReadings.hpp"
#include "collect/HardwareReplay.hpp"
#include "collect/windows/AdaReplay.hpp"
#include "core/HardwareSummary.hpp"

#include <cmath>
#include <cstdio>

namespace {
using namespace procglass;
using namespace std::chrono_literals;
using windows::AdaReplay;
constexpr auto slot = AdaReplay::slot;
constexpr GraphRow gpu{Resource::gpu, slot, true};

bool nearValue(double value, double expected) {
    return std::abs(value - expected) < 1e-8;
}

bool checkHistory(SamplingInterval interval) {
    auto replay = AdaReplay::create();
    if (!replay)
        return false;
    CpuCapture capture(AdaReplay::devices(), ReplayCpuReading::ticksPerSecond);
    const auto& source = capture.snapshot();
    if (source.devices.gpus[slot].label != "Simulated Ada AD102" ||
        resolveGraphs({}, source.devices, slot).rows[2].slot != slot)
        return false;
    CpuSnapshot tray, pinned;
    const auto& history = source.hardware;
    for (auto at = 0ms; at <= 15s; at += 100ms) {
        if (at % interval.duration() == 0ms)
            capture.observe(at, at, replayCpu(at), replayHardware(at), interval);
        allocations = 0;
        counting = at >= 300ms;
        const auto changed = replay->advance(capture, at, true);
        counting = false;
        const bool active = (at >= 200ms && at < 12s) || at >= 14100ms;
        if (allocations || changed != (active || at == 12s) || active != history.usingGpuCounters(slot) ||
            history.usingGpuCounters(0) || replay->advance(capture, at + 99ms, true) ||
            replay->nextDeadline() != at + 100ms)
            return false;
        if (active && AdaReplay::latestCounterEnd(history) != at)
            return false;
        if (at == 3100ms &&
            !nearValue(latestReading(source.history, history, gpu, AdaReplay::latestCounterEnd(history)).value, .64))
            return false;
        if (at == 3s || at == 12s || at == 15s) {
            source.publishTo(tray, false, true);
            const auto reading = latestReading(tray.history, tray.hardware, gpu, tray.end);
            const auto expected = at == 3s ? .97 : at == 12s ? .92 : .08;
            if (!nearValue(reading.value, expected))
                return false;
        }
        if (at == 3s)
            source.publishTo(pinned, true);
    }
    CpuSnapshot reopened;
    source.publishTo(reopened, true);
    const auto& view = reopened.hardware;
    const auto spike = summarizeHardware(view, Metric::gpuExecution, 2500ms, 3500ms, slot);
    const auto gap = summarizeHardware(view, Metric::gpuBandwidth, 11s, 15s, slot);
    if (!nearValue(spike.peak, .97) || !nearValue(spike.mean, .673) || spike.covered != 1s || gap.covered != 1900ms ||
        !nearValue(view.valueAt(Metric::gpuBandwidth, 8100ms, slot), .86) ||
        !nearValue(view.valueAt(Metric::gpuBusy, 12300ms, slot), .92) ||
        std::isfinite(view.valueAt(Metric::gpuExecution, 12300ms, slot)) ||
        std::isfinite(view.valueAt(Metric::gpuExecution, 2950ms, 0)) ||
        !nearValue(pinned.hardware.valueAt(Metric::gpuExecution, 2950ms, slot), .97) ||
        std::isfinite(pinned.hardware.valueAt(Metric::gpuExecution, 3050ms, slot)))
        return false;
    // Disabling or missing a deadline must not bridge to the previous session.
    return replay->advance(capture, 15100ms, false) && !history.usingGpuCounters(slot) &&
           !replay->advance(capture, 15200ms, true) && replay->advance(capture, 15300ms, true) &&
           replay->advance(capture, 15800ms, true) && !history.usingGpuCounters(slot) &&
           !replay->advance(capture, 15900ms, true) && replay->advance(capture, 16s, true) &&
           !std::isfinite(history.valueAt(Metric::gpuExecution, 15150ms, slot)) &&
           !std::isfinite(history.valueAt(Metric::gpuExecution, 15500ms, slot)) &&
           nearValue(history.valueAt(Metric::gpuExecution, 15950ms, slot), .08);
}
} // namespace

int main() {
    for (int step : {1, 5})
        if (!checkHistory(SamplingInterval{step})) {
            std::fprintf(stderr, "Ada desktop replay failed at %d ms\n", step * 100);
            return 1;
        }
    return 0;
}
