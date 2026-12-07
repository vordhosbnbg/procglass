#include "collect/linux/CpuRecorder.hpp"
#include "collect/linux/HardwareReplay.hpp"
#include "core/HardwareSummary.hpp"
#include <chrono>
#include <cmath>

using namespace procglass;
using namespace std::chrono_literals;

int main() {
    constexpr auto gib = 1024.0 * 1024 * 1024;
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
    HardwareReading a;
    a.memory = MemoryReading{8192, 4096, 2048};
    a.disk = DeviceCounters{1, 100, 200, 8};
    a.network = DeviceCounters{2, 10, 30};
    a.ioStall = 100;
    auto b = a;
    b.memory->anonymousResidentBytes = 3072;
    b.disk->read += 1000;
    b.network->written += 1500;
    *b.ioStall += 250000;
    capture.observe(0ms, 0ms, CpuCounters{0, 0}, a);
    capture.observe(500ms, 500ms, CpuCounters{75, 25, 5}, b);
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
    capture.observe(1500ms, 1500ms, std::nullopt, replacement);
    sample = capture.snapshot().hardware.at(1s);
    if (!sample || std::isfinite(sample->measured[Metric::diskRead]) || std::isfinite(sample->measured[Metric::cpu]) ||
        sample->measured[Metric::transmit] != 0)
        return 1;
    capture.observe(5s, 2s, std::nullopt, replacement);
    if (capture.snapshot().hardware.at(4s))
        return 1;
    capture.observe(302s, 299s, std::nullopt, {});
    if (capture.snapshot().hardware.at(1s) || !saved.hardware.at(200ms))
        return 1;
}
