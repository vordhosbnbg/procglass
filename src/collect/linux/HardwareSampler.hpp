#pragma once

#include "collect/linux/GpuSampler.hpp"
#include "collect/linux/HardwareCounters.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
struct HardwareReading {
    GpuPercentages gpu;
    VramReadings vram;
    std::optional<MemoryReading> memory;
    std::optional<DeviceCounters> disk, network;
    std::optional<std::uint64_t> cpuStall, memoryStall, ioStall;
};

class HardwareSampler {
  public:
    HardwareSampler();
    [[nodiscard]] const DeviceNames& devices() const {
        return devices_;
    }
    [[nodiscard]] std::optional<DeviceCounters> readDisk() const;
    [[nodiscard]] HardwareReading read();

  private:
    DeviceNames devices_;
    GpuSampler gpus_;
    std::string diskGenerationPath_;
    std::string interfaceIndexPath_;
};

[[nodiscard]] HardwareInterval hardwareInterval(Milliseconds begin, Milliseconds end, const HardwareReading& before,
                                                const HardwareReading& after);
} // namespace procglass
