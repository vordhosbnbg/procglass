#include "collect/CpuCapture.hpp"
#include "collect/HardwareReplay.hpp"
#include "core/HardwareSummary.hpp"
#include <chrono>
#include <cmath>

using namespace procglass;
using namespace std::chrono_literals;

bool replayDistributions() {
    CpuCapture capture({}, ReplayCpuReading::ticksPerSecond);
    for (int step = 0; step <= 210; ++step) {
        const auto time = step * 100ms;
        const auto cpu = replayCpuReading(time);
        capture.observe(time, time, cpu.aggregate, {}, {}, cpu.logical);
    }
    const auto& stacks = capture.snapshot().stacks;
    const auto* single = stacks.at(8s);
    const auto* spread = stacks.at(20s);
    const std::uint8_t oneBusy[]{CpuStackHistory::full, 0, 0, 0}, equal[]{50, 50, 50, 50};
    return single && spread && std::ranges::equal(stacks.values(*single), oneBusy) &&
           std::ranges::equal(stacks.values(*spread), equal) && single->machineFraction() == .25 &&
           spread->machineFraction() == .25 && !stacks.at(15500ms) &&
           capture.snapshot().hardware.at(8s)->measured[Metric::cores] == 1;
}

bool replayVram() {
    constexpr double gib = 1024. * 1024 * 1024;
    CpuCapture capture({"", "", {{"Integrated", true}, {"Discrete", true}}});
    for (int step = 0; step <= 200; ++step) {
        const auto time = step * 100ms;
        capture.observe(time, time, {}, replayHardware(time));
    }
    CpuSnapshot copy;
    capture.snapshot().publishTo(copy, true);
    const auto& history = copy.hardware;
    const auto first = summarizeHardware(history, Metric::vramUsed, 7500ms, 8s, 1);
    const auto second = summarizeHardware(history, Metric::vramUsed, 8s, 10s, 0);
    return history.valueAt(Metric::vramUsed, 9s, 0) == 0 && history.valueAt(Metric::vramUsed, 9s, 1) == 6 * gib &&
           history.valueAt(Metric::vramTotal, 9s, 0) == gib / 2 &&
           history.valueAt(Metric::vramTotal, 9s, 1) == 12 * gib && first.start == gib && first.peak == 6 * gib &&
           first.end == 6 * gib && second.peak == 0 && history.valueAt(Metric::vramTotal, 17s, 1) == 12 * gib &&
           !std::isfinite(history.valueAt(Metric::vramUsed, 17s, 1)) &&
           history.valueAt(Metric::vramUsed, 19s, 1) == gib &&
           !std::isfinite(history.valueAt(Metric::vramTotal, 19s, 1));
}

bool independentDevices() {
    CpuCapture capture(replayDevices());
    constexpr auto rate = 1024. * 1024;
    for (int s = 0; s <= 7; ++s) {
        auto reading = replayHardware(s * 1s);
        if (s == 4 || s == 5)
            reading.disks[1].reset();
        capture.observe(s * 1s, s * 1s, {}, reading, SamplingInterval{10});
    }
    const auto& h = capture.snapshot().hardware;
    const auto primary = summarizeHardware(h, Metric::diskRead, 3s, 6s, 0, 0);
    const auto second = summarizeHardware(h, Metric::diskRead, 3s, 6s, 0, 1);
    const auto received = summarizeHardware(h, Metric::receive, 3s, 6s, 0, 1);
    return primary.covered == 3s && primary.mean == 64 * rate && second.covered == 0s &&
           h.valueAt(Metric::diskRead, 6500ms, 0, 1) == rate && received.mean == rate &&
           h.valueAt(Metric::receive, 3500ms, 0, 0) == 8 * rate &&
           !std::isfinite(h.valueAt(Metric::diskRead, 3500ms, 0, 2));
}
bool removeAndReaddBetweenSamples() {
    const auto devices = replayDevices();
    CpuCapture capture(devices);
    auto sources = resolveGraphs({}, devices).tracking;
    sources.disks.set(1);
    auto sample = [&](int step) {
        auto t = step * 100ms;
        capture.observe(t, t, {}, replayHardware(t, sources));
    };
    sample(0);
    sample(1);
    sources.disks.reset(1);
    capture.retainSources(sources);
    sources.disks.set(1);
    capture.retainSources(sources);
    sample(2);
    sample(3);
    const auto& h = capture.snapshot().hardware;
    return std::isfinite(h.valueAt(Metric::diskRead, 50ms, 0, 1)) &&
           !std::isfinite(h.valueAt(Metric::diskRead, 150ms, 0, 1)) &&
           std::isfinite(h.valueAt(Metric::diskRead, 150ms, 0, 0)) &&
           std::isfinite(h.valueAt(Metric::diskRead, 250ms, 0, 1));
}
bool thermalHistory() {
    const auto devices = replayDevices();
    CpuCapture capture(devices);
    auto sources = resolveGraphs({}, devices).tracking;
    sources.disks.set(1);
    const auto observe = [&](Milliseconds t, Milliseconds awake) {
        auto thermal = replayTemperatures(t);
        capture.observe(t, awake, {}, replayHardware(t));
        capture.observeTemperatures(t, awake, thermal, sources, 1s);
    };
    for (auto t = 0s; t <= 20s; t += 1s)
        observe(t, t);
    observe(30s, 21s);
    CpuSnapshot copy;
    capture.snapshot().publishTo(copy, true);
    const auto& history = copy.hardware;
    const auto peak = summarizeHardware(history, Metric::cpuTemperature, 1s, 11s);
    if (peak.peak != 79 || history.valueAt(Metric::gpuTemperature, 8s, 0) != 62 ||
        history.valueAt(Metric::gpuTemperature, 8s, 1) != 81 || history.valueAt(Metric::diskTemperature, 8s, 0) != 50 ||
        !std::isnan(history.valueAt(Metric::gpuTemperature, 17s, 1)) ||
        !std::isnan(history.valueAt(Metric::cpuTemperature, 25s, 0)))
        return false;
    const auto second = summarizeHardware(history, Metric::diskTemperature, 1s, 11s, 0, 1);
    observe(331s, 322s);
    return second.peak == 41 && history.latestTemperature(Metric::diskTemperature, 0, 1) == 37 &&
           !std::isfinite(capture.snapshot().hardware.valueAt(Metric::cpuTemperature, 8s, 0)) &&
           history.valueAt(Metric::cpuTemperature, 8s, 0) == 79;
}

bool mixedThermalCadence() {
    const auto devices = replayDevices();
    CpuCapture capture(devices);
    const auto sources = resolveGraphs({}, devices).tracking;
    auto sample = replayTemperatures(0ms);
    sample.cpu = 60;
    sample.disks[0] = 45;
    capture.observeTemperatures(0ms, 0ms, sample, sources, 100ms);
    sample.cpu = 61;
    sample.disks[0] = 99;
    capture.observeTemperatures(100ms, 100ms, sample, sources, 100ms, false);
    const auto& history = capture.snapshot().hardware;
    if (history.valueAt(Metric::cpuTemperature, 50ms, 0) != 60 ||
        history.latestTemperature(Metric::cpuTemperature, 0) != 61 ||
        history.latestTemperature(Metric::diskTemperature, 0) != 45)
        return false;
    sample.disks[0] = 46;
    capture.observeTemperatures(1s, 1s, sample, sources, 100ms);
    return history.valueAt(Metric::diskTemperature, 500ms, 0) == 45 &&
           history.latestTemperature(Metric::diskTemperature, 0) == 46 &&
           !std::isfinite(history.valueAt(Metric::cpuTemperature, 500ms, 0));
}

bool independentDiskClocks() {
    CpuCapture capture;
    capture.observeDiskTemperature(0, 10ms, 10ms, 42, 1s);
    capture.observeDiskTemperature(1, 150ms, 150ms, 44, 1s);
    capture.observeDiskTemperature(0, 1020ms, 1020ms, 45, 1s);
    capture.observeDiskTemperature(1, 1210ms, 1210ms, 46, 1s);
    const auto& history = capture.snapshot().hardware;
    if (history.latestTemperatureReading(Metric::diskTemperature, 0, 0).time != 1020ms ||
        history.valueAt(Metric::diskTemperature, 50ms, 0, 0) != 42 ||
        std::isfinite(history.valueAt(Metric::diskTemperature, 50ms, 0, 1)) ||
        history.valueAt(Metric::diskTemperature, 1100ms, 0, 1) != 44)
        return false;
    capture.observeDiskTemperature(0, 3021ms, 3021ms, 52, 1s);
    capture.observeDiskTemperature(1, 2210ms, 1400ms, 51, 1s);
    return !std::isfinite(history.valueAt(Metric::diskTemperature, 2s, 0, 0)) &&
           !std::isfinite(history.valueAt(Metric::diskTemperature, 2s, 0, 1));
}

bool partialMemory() {
    HardwareReading before, after;
    before.memory = MemoryReading{8192, 4096, {}};
    after.memory = MemoryReading{8192, 2048, {}};
    const auto missing = hardwareInterval(0ms, 100ms, before, after);
    if (missing.measured[Metric::usedRam] != 4096 || missing.usedRamAtEnd != 6144 ||
        missing.measured[Metric::available] != 4096 || missing.availableAtEnd != 2048 ||
        std::isfinite(missing.measured[Metric::residentAnon]) || std::isfinite(missing.residentAtEnd))
        return false;
    before.memory->anonymousResidentBytes = 0;
    after.memory->anonymousResidentBytes = 0;
    const auto zero = hardwareInterval(0ms, 100ms, before, after);
    after.memory->anonymousResidentBytes.reset();
    const auto lost = hardwareInterval(100ms, 200ms, before, after);
    return zero.measured[Metric::residentAnon] == 0 && zero.residentAtEnd == 0 &&
           !std::isfinite(lost.measured[Metric::residentAnon]) && !std::isfinite(lost.residentAtEnd);
}

bool swapHistory() {
    HardwareReading a, b;
    a.memory = MemoryReading{20, 10, 5, SwapReading{8, 0}};
    b.memory = MemoryReading{20, 9, 6, SwapReading{16, 12}};
    a.swapIo = DeviceCounters{0, 0, 1024};
    b.swapIo = DeviceCounters{0, 1024, 1024};
    HardwareHistory history(3);
    const auto first = hardwareInterval(0ms, 500ms, a, b);
    if (!history.append(first) || first.measured[Metric::swapFraction] != 0 ||
        first.endValue(Metric::swapTotal, 0) != 16 || first.measured[Metric::swapIn] != 2048 ||
        first.measured[Metric::swapOut] != 0)
        return false;
    const auto reset = hardwareInterval(500ms, 2s, b, a);
    if (!history.append(reset) || reset.measured[Metric::swapFraction] != .75 ||
        std::isfinite(reset.measured[Metric::swapIn]))
        return false;
    const auto used = summarizeHardware(history, Metric::swapUsed, 250ms, 2s);
    const auto rate = summarizeHardware(history, Metric::swapIn, 250ms, 2s);
    if (used.start != 0 || used.peak != 12 || used.end != 0 || used.covered != 1750ms || rate.covered != 250ms ||
        rate.mean != 2048 || rate.integral != 512)
        return false;
    b.memory->swap = SwapReading{};
    const auto disabled = hardwareInterval(2s, 3s, a, b);
    HardwareHistory tray(3);
    if (!history.append(disabled) || !history.hasSwap())
        return false;
    history.publishTrayTo(tray);
    if (!history.append({3s, 4s, {}}) || !history.hasSwap() || !history.append({4s, 5s, {}}) || history.hasSwap() ||
        !tray.hasSwap())
        return false;
    history.publishTrayTo(tray);
    if (tray.hasSwap())
        return false;
    history.clear();
    if (!history.append(first) || !history.hasSwap())
        return false;
    history.clear();
    if (!history.append({0s, 1s, {}}) || history.hasSwap())
        return false;
    a.retainSources({}, 0, 0);
    return !a.swapIo && !std::isfinite(disabled.measured[Metric::swapUsed]) && disabled.measured[Metric::usedRam] == 10;
}

int main() {
    if (!swapHistory() || !partialMemory())
        return 1;
    if (!thermalHistory() || !mixedThermalCadence() || !independentDiskClocks())
        return 1;
    if (!replayDistributions() || !replayVram() || !independentDevices() || !removeAndReaddBetweenSamples())
        return 1;
    // The same disk and network throughput must survive every sampling cadence.
    for (auto elapsed : {100ms, 1000ms, 10000ms}) {
        HardwareReading before;
        before.disk = DeviceCounters{1, 0, 0};
        before.network = DeviceCounters{2, 0, 0};
        auto after = before;
        constexpr std::uint64_t rate = 10 * 1024 * 1024;
        const auto bytes = rate * elapsed.count() / 1000;
        after.disk->read = after.disk->written = bytes;
        after.network->read = after.network->written = bytes;
        const auto interval = hardwareInterval(0ms, elapsed, before, after);
        for (auto metric : {Metric::diskRead, Metric::diskWrite, Metric::receive, Metric::transmit})
            if (interval.measured[metric] != rate)
                return 1;
    }
    constexpr auto gib = 1024.0 * 1024 * 1024;
    const auto fraction = hardwareInterval(4s, 4100ms, replayHardware(4s), replayHardware(4100ms));
    const auto full = hardwareInterval(0s, 10s, replayHardware(0s), replayHardware(10s));
    // Disk counters count whole sectors; each 100 ms rate may differ by one sector per observation.
    if (std::abs(fraction.measured[Metric::diskRead] - 64 * 1024 * 1024) > 5120 ||
        std::llround(full.measured[Metric::diskRead] * 10) != (10 + 3 * 63) * 1024 * 1024 ||
        replayCpu(4100ms).busyTicks <= replayCpu(4s).busyTicks ||
        replayCpu(16s).busyTicks != replayCpu(15s).busyTicks || replayCpu(16s).idleTicks != replayCpu(15s).idleTicks)
        return 1;
    HardwareHistory replay(8);
    for (int i = 0; i < 7; ++i)
        if (!replay.append(hardwareInterval(i * 1s, (i + 1) * 1s, replayHardware(i), replayHardware(i + 1))))
            return 1;
    const auto used = summarizeHardware(replay, Metric::usedRam, 2s, 5s);
    if (replay.at(5500ms)->measured[Metric::usedRam] != 9 * gib || used.start != 6 * gib || used.end != 9 * gib ||
        used.peak != 9 * gib || used.end - used.start != 3 * gib)
        return 1;
    auto invalid = replayHardware(5);
    invalid.memory->availableBytes = invalid.memory->totalBytes + 1;
    if (std::isfinite(hardwareInterval(4s, 5s, replayHardware(4), invalid).measured[Metric::usedRam]) ||
        std::isfinite(hardwareInterval(5s, 6s, {}, replayHardware(6)).measured[Metric::usedRam]))
        return 1;
    CpuCapture capture({"diskA", "ethA"}, 100);
    constexpr SamplingInterval oneSecond{10};
    HardwareReading a;
    a.memory = MemoryReading{8192, 4096, 2048};
    a.disk = DeviceCounters{1, 100, 200, 8};
    a.network = DeviceCounters{2, 10, 30};
    a.ioStall = 100;
    auto b = a;
    b.memory->anonymousResidentBytes = 3072;
    b.disk->read += 512000;
    b.network->written += 1500;
    *b.ioStall += 250000;
    capture.observe(0ms, 0ms, CpuCounters{0, 0}, a, oneSecond);
    capture.observe(500ms, 500ms, CpuCounters{75, 25, 5}, b, oneSecond);
    const auto saved = capture.snapshot();
    const auto* sample = saved.hardware.at(200ms);
    if (!sample || saved.devices.disk != "diskA" || sample->measured[Metric::cpu] != .75 ||
        sample->measured[Metric::cores] != 1.4 || sample->measured[Metric::diskRead] != 1024000 ||
        sample->measured[Metric::transmit] != 3000 || sample->measured[Metric::ioStall] != .5 ||
        sample->measured[Metric::residentAnon] != 2048 || sample->residentAtEnd != 3072 ||
        std::isfinite(sample->measured[Metric::memoryStall]))
        return 1;
    auto replacement = b;
    ++replacement.disk->generation;
    capture.observe(1500ms, 1500ms, std::nullopt, replacement, oneSecond);
    sample = capture.snapshot().hardware.at(1s);
    if (!sample || std::isfinite(sample->measured[Metric::diskRead]) || std::isfinite(sample->measured[Metric::cpu]) ||
        sample->measured[Metric::transmit] != 0)
        return 1;
    capture.observe(5s, 2s, std::nullopt, replacement, oneSecond);
    if (capture.snapshot().hardware.at(4s))
        return 1;
    capture.observe(302s, 299s, std::nullopt, {}, oneSecond);
    if (capture.snapshot().hardware.at(1s) || !saved.hardware.at(200ms))
        return 1;
}
