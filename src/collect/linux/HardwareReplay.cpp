#include "collect/linux/HardwareReplay.hpp"
#include <algorithm>
namespace procglass {
using namespace std::chrono_literals;
CpuCounters replayCpu(Milliseconds elapsed) {
    // The CPU level repeats every 12 seconds and every sixteenth second has no ticks.
    static constexpr auto prefix = [] {
        constexpr std::array<unsigned, 12> levels{12, 10, 17, 42, 82, 100, 74, 46, 25, 18, 0, 11};
        std::array<CpuCounters, 49> totals{};
        for (size_t s = 0; s < 48; ++s) {
            totals[s + 1] = totals[s];
            if (s % 16 != 15) {
                totals[s + 1].busyTicks += levels[s % levels.size()];
                totals[s + 1].idleTicks += 100 - levels[s % levels.size()];
            }
        }
        return totals;
    }();
    const auto cycles = elapsed / 48s, s = (elapsed % 48s) / 1s;
    const auto part = (elapsed % 1s).count();
    auto ticks = [&](auto field) {
        return cycles * (prefix.back().*field) + (prefix[s].*field) +
               ((prefix[s + 1].*field) - (prefix[s].*field)) * part / 1000;
    };
    return {ticks(&CpuCounters::busyTicks), ticks(&CpuCounters::idleTicks)};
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
    h.memory = MemoryReading{16 * 1024 * mib, (retained ? 7 : 10) * 1024 * mib, 3 * 1024 * mib + retained};
    h.disk =
        DeviceCounters{1, (ms + 63 * burst + stalled) * (mib / 512) / 1000, (ms + 3 * stalled) * (mib / 512) / 1000};
    h.network = DeviceCounters{2, (ms + 7 * burst) * mib / 1000, (ms + 15 * upload) * mib / 1000};
    h.cpuStall = ms * 2 + burst * 30;
    h.memoryStall = ms;
    h.ioStall = ms * 10 + stalled * 740;
    return h;
}
} // namespace procglass
