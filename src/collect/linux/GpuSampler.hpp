#pragma once
#include "collect/CounterValues.hpp"
#include "collect/WorkloadValues.hpp"
#include <filesystem>
#include <memory>

namespace procglass {
class IntelMemory;
class GpuSampler {
  public:
    explicit GpuSampler(std::vector<GpuAdapter>& adapters,
                        const std::filesystem::path& pciDevices = "/sys/bus/pci/devices",
                        const std::filesystem::path& events = "/sys/bus/event_source/devices");
    ~GpuSampler();
    void read(HardwareReading& reading, const TrackingSources& sources, Temperatures* temperatures = nullptr);
    void retainSources(const TrackingSources& sources);

    [[nodiscard]] bool canProfile(std::size_t slot) const;
    void readClientUsage(const TrackingSources& sources, GpuUsageBatches& output);
    void readClientMemory(const TrackingSources& sources, GpuMemorySnapshots& output,
                          std::span<const unsigned> drmPids = {});

  private:
    struct Nvidia;
    struct Device;
    [[nodiscard]] float readTemperature(Device& device);
    bool clientDevice(Device& device);
    std::unique_ptr<Nvidia> nvidia_;
    std::unique_ptr<IntelMemory> intelMemory_;
    std::vector<Device> devices_;
};
} // namespace procglass
