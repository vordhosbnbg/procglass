#include "collect/linux/HardwareReplay.hpp"
#include <algorithm>
namespace procglass {
HardwareReading replayHardware(std::uint64_t second) {
    constexpr std::uint64_t mib = 1024 * 1024;
    const auto cycle = second / 20, phase = second % 20;
    auto secondsIn = [&](unsigned first, unsigned past) -> std::uint64_t {
        return cycle * (past - first) + std::clamp<std::uint64_t>(phase, first, past) - first;
    };
    const auto burst = secondsIn(3, 6), stalled = secondsIn(10, 14), upload = secondsIn(14, 17);
    const auto retained = phase >= 5 && phase <= 17 ? 768 * mib : 0;
    HardwareReading h;
    h.memory = MemoryReading{16 * 1024 * mib, (retained ? 7 : 10) * 1024 * mib, 3 * 1024 * mib + retained};
    h.disk = DeviceCounters{1, (second + 63 * burst + stalled) * (mib / 512), (second + 3 * stalled) * (mib / 512)};
    h.network = DeviceCounters{2, (second + 7 * burst) * mib, (second + 15 * upload) * mib};
    h.cpuStall = second * 2000 + burst * 30000;
    h.memoryStall = second * 1000;
    h.ioStall = second * 10000 + stalled * 740000;
    return h;
}
} // namespace procglass
