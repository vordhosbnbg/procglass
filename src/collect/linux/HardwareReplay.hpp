#pragma once
#include "collect/linux/HardwareSampler.hpp"

namespace procglass {
// Deterministic cumulative fixture at an elapsed whole second. Both desktop sources use hardwareInterval.
[[nodiscard]] HardwareReading replayHardware(std::uint64_t second);
} // namespace procglass
