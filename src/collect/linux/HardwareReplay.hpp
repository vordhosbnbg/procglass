#pragma once
#include "collect/linux/HardwareSampler.hpp"
#include "collect/linux/SystemCpu.hpp"

namespace procglass {
[[nodiscard]] DeviceNames replayDevices();
// Deterministic cumulative counters, independent of how often the fixture is sampled.
[[nodiscard]] HardwareReading replayHardware(Milliseconds elapsed);
[[nodiscard]] HardwareReading replayHardware(Milliseconds elapsed, const TrackingSources& sources);
[[nodiscard]] Temperatures replayTemperatures(Milliseconds elapsed);
struct ReplayCpuReading {
    static constexpr int ticksPerSecond = 1000;
    CpuCounters aggregate{};
    std::array<std::optional<CpuCounters>, 4> logical;
};
[[nodiscard]] ReplayCpuReading replayCpuReading(Milliseconds elapsed);
inline CpuCounters replayCpu(Milliseconds elapsed) {
    return replayCpuReading(elapsed).aggregate;
}
inline HardwareReading replayHardware(std::uint64_t second) {
    return replayHardware(std::chrono::seconds(second));
}
} // namespace procglass
