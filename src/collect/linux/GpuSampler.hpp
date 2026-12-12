#pragma once
#include "collect/WorkloadValues.hpp"
#include <filesystem>
#include <memory>

namespace procglass {
class GpuSampler {
  public:
    explicit GpuSampler(std::vector<GpuAdapter>& adapters,
                        const std::filesystem::path& pciDevices = "/sys/bus/pci/devices");
    ~GpuSampler();
    [[nodiscard]] GpuPercentages read(VramReadings& vram, const TrackingSources& sources,
                                      Temperatures* temperatures = nullptr);

    [[nodiscard]] bool canProfile(std::size_t slot) const;
    void readClientUsage(const TrackingSources& sources, GpuUsageBatches& output);
    void readClientMemory(const TrackingSources& sources, GpuMemorySnapshots& output);

  private:
    struct Nvidia;
    struct Device;
    [[nodiscard]] float readTemperature(Device& device);
    bool clientDevice(Device& device);
    std::unique_ptr<Nvidia> nvidia_;
    std::vector<Device> devices_;
};
} // namespace procglass
