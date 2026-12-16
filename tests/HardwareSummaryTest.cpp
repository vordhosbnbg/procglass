#include "core/HardwareSummary.hpp"
#include <chrono>
#include <cmath>

using namespace procglass;
using namespace std::chrono_literals;

bool timedBusy() {
    HardwareHistory writer(3), reader(1);
    HardwareInterval stale{0ms, 1s, {}};
    stale.gpu.percent[0] = 100;
    stale.gpu.percent[1] = 25;
    if (!writer.append(stale))
        return false;
    const std::array first{GaugeInterval{100ms, 308ms, 0, 0}, GaugeInterval{308ms, 515ms, 1, 1},
                           GaugeInterval{720ms, 925ms, .5f, .5f}};
    writer.observeBusy(0, first);
    const auto summary = summarizeHardware(writer, Metric::gpuBusy, 0ms, 1s, 0);
    if (summary.covered != 620ms || summary.peak != 1 || writer.valueAt(Metric::gpuBusy, 307ms, 0) != 0 ||
        writer.valueAt(Metric::gpuBusy, 308ms, 0) != 1 || std::isfinite(writer.valueAt(Metric::gpuBusy, 515ms, 0)) ||
        writer.valueAt(Metric::gpuBusy, 515ms, 1) != .25 || writer.liveBusy(0, 1129ms) != .5 ||
        std::isfinite(writer.liveBusy(0, 1130ms)) || std::isfinite(writer.liveBusy(0, 600ms)))
        return false;
    writer.publishTrayTo(reader);
    writer.observeBusy(0, std::array{GaugeInterval{925ms, 1128ms, .25f, .25f}});
    if (std::isfinite(writer.valueAt(Metric::gpuBusy, 250ms, 0)) || reader.valueAt(Metric::gpuBusy, 250ms, 0) != 0)
        return false;
    writer.discardBefore(1300ms);
    return writer.timedBusy(0) && !writer.latestBusy(0) && !std::isfinite(writer.valueAt(Metric::gpuBusy, 600ms, 0)) &&
           reader.latestBusy(0) && reader.latestBusy(0)->end == 925ms;
}

int main() {
    if (!timedBusy())
        return 1;
    HardwareHistory history(4);
    auto add = [&](Milliseconds first, Milliseconds past, double rate, double cores, double resident, double final) {
        HardwareInterval i{first, past, {}};
        i.gpu.percent[0] = first == 0s ? 100 : 0;
        i.gpu.percent[1] = first == 0s ? GpuPercentages::missing : 25;
        i.measured[Metric::diskRead] = rate;
        i.measured[Metric::cores] = cores;
        i.measured[Metric::cpu] = cores / 4;
        i.measured[Metric::residentAnon] = resident;
        i.residentAtEnd = final;
        return history.append(i);
    };
    if (!add(0s, 1s, 10, .5, 100, 110) || !add(2s, 2500ms, 100, 2, 110, 150) || !add(2500ms, 4s, 20, 1, 150, 150))
        return 1;
    const auto disk = summarizeHardware(history, Metric::diskRead, 500ms, 3500ms);
    const auto cores = summarizeHardware(history, Metric::cores, 500ms, 3500ms);
    const auto cpu = summarizeHardware(history, Metric::cpu, 500ms, 3500ms);
    const auto mem = summarizeHardware(history, Metric::residentAnon, 500ms, 3500ms);
    if (disk.covered != 2s || disk.integral != 75 || disk.peak != 100 || cores.integral != 2.25 || cpu.mean != .28125 ||
        mem.start != 100 || mem.peak != 150 || mem.end != 150 || mem.end - mem.start != 50)
        return 1;
    const auto a = summarizeHardware(history, Metric::gpuBusy, 500ms, 3500ms, 0);
    const auto b = summarizeHardware(history, Metric::gpuBusy, 500ms, 3500ms, 1);
    if (a.covered != 2s || a.peak != 1 || a.mean != .25 || b.covered != 1500ms || b.mean != .25 || b.peak != .25 ||
        std::isfinite(b.start))
        return 1;
    const auto exact = summarizeHardware(history, Metric::residentAnon, 0ms, 1s);
    const auto before = summarizeHardware(history, Metric::diskRead, -2500ms, 500ms);
    const auto missing = summarizeHardware(history, Metric::diskRead, -3s, 0s);
    const auto interrupted = summarizeHardware(history, Metric::residentAnon, 1200ms, 3s);
    if (exact.end != 110 || exact.peak != 110 || before.covered != 500ms || before.integral != 5 ||
        missing.covered != 0ms || std::isfinite(missing.mean) || std::isfinite(interrupted.start) ||
        interrupted.end != 150)
        return 1;
    const std::array counters{GpuCounterInterval{2100ms, 2200ms, .0025, .75},
                              GpuCounterInterval{2300ms, 2400ms, 0, .25}};
    history.observeGpuCounters(1, counters);
    const auto execution = summarizeHardware(history, Metric::gpuExecution, 2s, 2500ms, 1);
    const auto bandwidth = summarizeHardware(history, Metric::gpuBandwidth, 2s, 2500ms, 1);
    if (execution.covered != 200ms || execution.peak != .0025 || bandwidth.mean != .5 ||
        history.valueAt(Metric::gpuExecution, 2350ms, 1) != 0 ||
        std::isfinite(history.valueAt(Metric::gpuExecution, 2250ms, 1)) ||
        std::isfinite(history.valueAt(Metric::gpuBandwidth, 2350ms, 0)) ||
        history.liveCounter(Metric::gpuExecution, 1, 2150ms) != .0025 ||
        history.liveCounter(Metric::gpuExecution, 1, 2450ms) != 0 ||
        std::isfinite(history.liveCounter(Metric::gpuExecution, 1, 2500ms)))
        return 1;
    history.observeGpuCounters(GpuPercentages::capacity, {});
    if (history.usingGpuCounters(1) || history.valueAt(Metric::gpuBandwidth, 2350ms, 1) != .25 ||
        history.valueAt(Metric::gpuBusy, 2350ms, 1) != .25)
        return 1;
    history.discardBefore(2250ms);
    if (std::isfinite(history.valueAt(Metric::gpuBandwidth, 2150ms, 1)))
        return 1;
    const auto clipped = summarizeHardware(history, Metric::diskRead, 2s, 3s);
    if (clipped.covered != 750ms || clipped.integral != 35)
        return 1;
}
