#pragma once
#include "collect/linux/HardwareSampler.hpp"
#include "collect/linux/SystemCpu.hpp"

namespace procglass {
// Deterministic cumulative counters, independent of how often the fixture is sampled.
[[nodiscard]] HardwareReading replayHardware(Milliseconds elapsed);
[[nodiscard]] CpuCounters replayCpu(Milliseconds elapsed);
inline HardwareReading replayHardware(std::uint64_t second) {
    return replayHardware(std::chrono::seconds(second));
}
} // namespace procglass
