#include "collect/CpuCapture.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/CpuContinuity.hpp"

#include <cmath>

namespace {
using namespace procglass;
using namespace procglass::windows;
using namespace std::chrono_literals;

bool checkCounters() {
    using windows::detail::cpuPosition;
    if (cpuPosition(L"0,0") != 0 || cpuPosition(L"1,0") != 64 || cpuPosition(L"127,63") != 8191 ||
        cpuPosition(L"_Total") || cpuPosition(L"1,_Total") || cpuPosition(L"0,64") || cpuPosition(L"128,0") ||
        cpuPosition(L"0,") || cpuPosition(L"0,1,2"))
        return false;
    windows::detail::CpuContinuity continuity;
    LogicalCpuCounters perCpu(65);
    perCpu[0] = CpuCounters{100, 100};
    perCpu[64] = CpuCounters{10, 10};
    const auto sample = [&] { return continuity.accept(CpuSource::performanceCounters, 2, perCpu); };
    if (!sample())
        return false;
    perCpu[0] = CpuCounters{200, 200};
    perCpu[64] = CpuCounters{1, 1}; // Both aggregate counters still increased.
    if (sample() || !sample())
        return false;
    perCpu[1] = CpuCounters{300, 300};
    perCpu[64].reset();
    if (sample() || !sample())
        return false;
    perCpu[0].reset();
    if (sample() || continuity.source() != CpuSource::unavailable)
        return false;
    perCpu[0] = CpuCounters{400, 400};
    if (!sample() || continuity.accept(CpuSource::systemTimes, 2, {}) ||
        !continuity.accept(CpuSource::systemTimes, 2, {}) || continuity.accept(CpuSource::systemTimes, 3, {}))
        return false;
    return !continuity.accept(CpuSource::unavailable, 2, {}) && sample();
}

bool checkTemperatures() {
    CpuCapture capture;
    TrackingSources tracked;
    tracked.gpuBusy.set(1);
    Temperatures readings;
    readings.gpus[1] = 62;
    capture.observeTemperatures(0ms, 0ms, readings, tracked, 1s, false);
    readings.gpus[1] = 67;
    capture.observeTemperatures(1s, 1s, readings, tracked, 1s, false);
    constexpr auto metric = Metric::gpuTemperature;
    const auto& history = capture.snapshot().hardware;
    if (history.valueAt(metric, 500ms, 1) != 62 || std::isfinite(history.valueAt(metric, 500ms, 0)) ||
        history.latestTemperatureReading(metric, 1).until != 3s)
        return false;
    capture.observeTemperatures(2s, 2s, {}, tracked, 1s, false);
    if (std::isfinite(history.latestTemperature(metric, 1)) || std::isfinite(history.valueAt(metric, 1500ms, 1)))
        return false;
    capture.observeTemperatures(3s, 3s, readings, tracked, 1s, false);
    capture.observeTemperatures(4s, 3s, readings, tracked, 1s, false);
    capture.observeTemperatures(8s, 7s, readings, tracked, 1s, false);
    capture.retainSources({});
    return !std::isfinite(history.valueAt(metric, 3500ms, 1)) && !std::isfinite(history.valueAt(metric, 6s, 1)) &&
           !std::isfinite(history.latestTemperature(metric, 1));
}
bool checkSleep() {
    const ClockReading start{100ms, 100ms}, resumed{260ms, 110ms};
    if (remainedAwake(start, resumed) || remainedAwake(resumed, start) || !remainedAwake(start, {110ms, 108ms}) ||
        remainedAwake(start, {110ms, 107ms}))
        return false;
    // A short sleep falls inside the usual 2x cadence limit. Only the awake clock identifies the gap.
    CpuCapture capture({}, CpuSampler::ticksPerSecond);
    HardwareReading reading;
    reading.memory = MemoryReading{1024, 512, {}};
    capture.observe(start.boot, start.awake, CpuCounters{10, 20}, reading);
    capture.observe(resumed.boot, resumed.awake, CpuCounters{15, 25}, reading);
    capture.observe(360ms, 210ms, CpuCounters{20, 30}, reading);
    const auto& view = capture.snapshot();
    return view.history.summarize(100ms, 360ms).covered == 100ms &&
           !std::isfinite(view.hardware.valueAt(Metric::usedRam, 150ms, 0)) &&
           view.hardware.valueAt(Metric::usedRam, 300ms, 0) == 512;
}
} // namespace

int main() {
    return checkCounters() && checkSleep() && checkTemperatures() ? 0 : 1;
}
