#pragma once

#include "collect/linux/GpuSampler.hpp"
#include "collect/linux/IoSampler.hpp"
#include "collect/linux/ThermalSampler.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
struct HardwareReading {
    void retainSources(const TrackingSources& sources, unsigned primaryDisk, unsigned primaryInterface);
    GpuPercentages gpu;
    VramReadings vram;
    IoCounters disks, interfaces;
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
    [[nodiscard]] unsigned defaultDisk() const {
        return defaultDisk_;
    }
    [[nodiscard]] std::optional<DeviceCounters> readDisk() const;
    [[nodiscard]] std::optional<DeviceCounters> readDisk(unsigned slot) const {
        return io_.disk(slot);
    }
    [[nodiscard]] HardwareReading read(Temperatures* temperatures = nullptr);
    void readDiskTemperatures(const HardwareReading& hardware, Temperatures& temperatures);
    void readGpuClientUsage(const TrackingSources& sources, GpuUsageBatches& out) {
        gpus_.readClientUsage(sources, out);
    }
    void readGpuClientMemory(const TrackingSources& sources, GpuMemorySnapshots& out) {
        gpus_.readClientMemory(sources, out);
    }
    void setTracking(const TrackingSources& sources) {
        tracking_ = sources;
    }

  private:
    DeviceNames devices_;
    GpuSampler gpus_;
    IoSampler io_;
    ThermalSampler thermal_;
    TrackingSources tracking_;
    unsigned defaultDisk_{missingDevice}, defaultInterface_{missingDevice};
};

[[nodiscard]] HardwareInterval hardwareInterval(Milliseconds begin, Milliseconds end, const HardwareReading& before,
                                                const HardwareReading& after);
} // namespace procglass
