#pragma once
#include "core/IntervalRing.hpp"
#include <limits>
#include <string>

namespace procglass {
// A missing metric leaves its own track uncovered. Zero is a valid observation.
inline constexpr double noReading = std::numeric_limits<double>::quiet_NaN();
enum class Resource { cpu, memory, disk, network };
enum class Metric : unsigned {
    cpu,
    cores,
    cpuStall,
    usedRam,
    available,
    residentAnon,
    ramTotal,
    memoryStall,
    diskRead,
    diskWrite,
    ioStall,
    receive,
    transmit,
    count
};
struct HardwareValues {
    std::array<double, static_cast<unsigned>(Metric::count)> values;
    HardwareValues() {
        values.fill(noReading);
    }
    double& operator[](Metric key) {
        return values[static_cast<unsigned>(key)];
    }
    double operator[](Metric key) const {
        return values[static_cast<unsigned>(key)];
    }
};
struct HardwareInterval {
    Milliseconds begin{}, end{};
    HardwareValues measured;
    // Gauges hold the observed start value until the next sample. Keep the actual reading at the right boundary.
    double usedRamAtEnd{noReading};
    double availableAtEnd{noReading};
    double residentAtEnd{noReading};
};
using HardwareHistory = IntervalRing<HardwareInterval>;

struct DeviceNames {
    std::string disk;
    std::string network;
};
} // namespace procglass
