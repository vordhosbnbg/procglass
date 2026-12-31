#include "collect/HardwareReplay.hpp"
#include <algorithm>
namespace procglass {
using namespace std::chrono_literals;
DeviceNames replayDevices() {
    return {"replay disk",
            "replay interface",
            {{"Replay integrated GPU", true, "replay-gpu-0"}, {"Replay discrete GPU", true, "replay-gpu-1"}},
            {{"replay disk", "replay-disk-0", DeviceKind::disk}, {"replay SSD", "replay-disk-1", DeviceKind::disk}},
            {{"replay interface", "replay-net-0", DeviceKind::interface},
             {"replay wireless", "replay-net-1", DeviceKind::interface}}};
}

ReplayCpuReading replayCpuReading(Milliseconds elapsed) {
    // At 8 s one CPU saturates. At 20 s all four do equal work at the same machine load.
    static constexpr auto prefix = [] {
        constexpr std::array<int, 12> levels{12, 10, 17, 42, 82, 100, 74, 46, 25, 18, 0, 11};
        std::array<std::array<CpuCounters, 4>, 49> totals{};
        for (int s = 0; s < 48; ++s) {
            totals[s + 1] = totals[s];
            if (s % 16 == 15)
                continue;
            const auto level = levels[s % levels.size()];
            for (int id = 0; id < 4; ++id) {
                const int busy = (s / 12) % 2 ? level : std::clamp(4 * level - 100 * id, 0, 100);
                totals[s + 1][id].busyTicks += busy * 10;
                totals[s + 1][id].idleTicks += (100 - busy) * 10;
            }
        }
        return totals;
    }();
    const auto cycles = elapsed / 48s, s = (elapsed % 48s) / 1s;
    const auto part = (elapsed % 1s).count();
    ReplayCpuReading result;
    for (unsigned id = 0; id < result.logical.size(); ++id) {
        auto ticks = [&](auto field) {
            return cycles * (prefix.back()[id].*field) + (prefix[s][id].*field) +
                   ((prefix[s + 1][id].*field) - (prefix[s][id].*field)) * part / 1000;
        };
        auto& core = result.logical[id].emplace(ticks(&CpuCounters::busyTicks), ticks(&CpuCounters::idleTicks));
        result.aggregate.busyTicks += core.busyTicks;
        result.aggregate.idleTicks += core.idleTicks;
    }
    return result;
}
HardwareReading replayHardware(Milliseconds elapsed) {
    constexpr std::uint64_t mib = 1024 * 1024;
    const auto cycle = elapsed / 20s;
    const auto phase = elapsed % 20s;
    auto timeIn = [&](Milliseconds first, Milliseconds past) {
        return (cycle * (past - first) + std::clamp(phase, first, past) - first).count();
    };
    const auto burst = timeIn(3s, 6s), stalled = timeIn(10s, 14s), upload = timeIn(14s, 17s);
    const auto retained = phase >= 5s && phase < 18s ? 768 * mib : 0;
    const auto ms = elapsed.count();
    HardwareReading h;
    h.gpu.percent[0] = phase < 8s ? 75 : 0;
    h.gpu.percent[1] = phase >= 8s && phase < 16s ? 92 : 12;
    if (phase >= 16s && phase < 18s)
        h.gpu.percent[1] = GpuPercentages::missing;
    // A fixed firmware carve-out on the integrated adapter and local memory on the discrete one.
    h.vram[0] = {phase < 8s ? 256 * mib : 0, 512 * mib};
    h.vram[1] = {phase >= 8s && phase < 16s ? 6 * 1024 * mib : 1024 * mib, 12 * 1024 * mib};
    if (phase >= 16s && phase < 18s)
        h.vram[1].used = VramReading::missing;
    if (phase >= 18s)
        h.vram[1].total = VramReading::missing;
    h.memory = MemoryReading{16 * 1024 * mib, (retained ? 7 : 10) * 1024 * mib, 3 * 1024 * mib + retained};
    h.memory->swap = SwapReading{4096 * mib, 512 * mib + retained};
    h.swapIo = DeviceCounters{0, timeIn(15s, 18s) * 256 * mib / 1000, timeIn(2s, 5s) * 256 * mib / 1000};
    h.disk = DeviceCounters{1, (ms + 63 * burst + stalled) * (mib / 512) / 1000 * 512,
                            (ms + 3 * stalled) * (mib / 512) / 1000 * 512};
    h.network = DeviceCounters{2, (ms + 7 * burst) * mib / 1000, (ms + 15 * upload) * mib / 1000};
    h.disks[0] = h.disk;
    h.disks[1] =
        DeviceCounters{3, (ms + 8 * upload) * (mib / 512) / 1000 * 512, (ms + 31 * burst) * (mib / 512) / 1000 * 512};
    h.interfaces[0] = h.network;
    h.interfaces[1] = DeviceCounters{4, (ms + 5 * upload) * mib / 1000, (ms + 2 * stalled) * mib / 1000};
    h.cpuStall = ms * 2 + burst * 30;
    h.memoryStall = ms;
    h.ioStall = ms * 10 + stalled * 740;
    return h;
}
HardwareReading replayHardware(Milliseconds elapsed, const TrackingSources& sources) {
    auto h = replayHardware(elapsed);
    h.retainSources(sources, 0, 0);
    return h;
}
Temperatures replayTemperatures(Milliseconds elapsed) {
    const auto phase = (elapsed / 1s) % 20;
    const auto rise = static_cast<float>(std::max<Milliseconds::rep>(0, 6 - std::abs(phase - 8)));
    Temperatures readings;
    readings.cpu = 43 + 6 * rise;
    readings.gpus[0] = 38 + 4 * rise;
    if (phase < 16 || phase >= 18)
        readings.gpus[1] = 51 + 5 * rise;
    readings.disks[0] = 32 + 3 * rise;
    readings.disks[1] = 29 + 2 * rise;
    return readings;
}
} // namespace procglass
