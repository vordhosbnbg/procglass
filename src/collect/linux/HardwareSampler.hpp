#pragma once

#include "collect/CounterValues.hpp"
#include "collect/linux/GpuSampler.hpp"
#include "collect/linux/IoSampler.hpp"
#include "collect/linux/ThermalSampler.hpp"

namespace procglass {
class HardwareSampler {
  public:
    HardwareSampler();
    [[nodiscard]] const DeviceNames& devices() const {
        return devices_;
    }
    [[nodiscard]] const IoSampler& io() const {
        return io_;
    }
    [[nodiscard]] unsigned defaultDisk() const {
        return defaultDisk_;
    }
    [[nodiscard]] std::optional<DeviceCounters> readDisk() const;
    [[nodiscard]] std::optional<DeviceCounters> readDisk(unsigned slot) const {
        return io_.disk(slot);
    }
    [[nodiscard]] HardwareReading read(Temperatures* temperatures = nullptr);
    ThermalSampler& thermals() {
        return thermal_;
    }
    void readGpuClientUsage(const TrackingSources& sources, GpuUsageBatches& out) {
        gpus_.readClientUsage(sources, out);
    }
    void readGpuClientMemory(const TrackingSources& sources, GpuMemorySnapshots& out,
                             std::span<const unsigned> drmPids = {}) {
        gpus_.readClientMemory(sources, out, drmPids);
    }
    [[nodiscard]] bool canProfile(std::size_t slot) const {
        return gpus_.canProfile(slot);
    }
    void retainGpuSources(const TrackingSources& sources) {
        gpus_.retainSources(sources);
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

} // namespace procglass
