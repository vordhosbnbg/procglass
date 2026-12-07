#pragma once
#include "core/GraphLayout.hpp"
#include <filesystem>
#include <memory>

namespace procglass {
class GpuSampler {
  public:
    explicit GpuSampler(std::vector<GpuAdapter>& adapters,
                        const std::filesystem::path& pciDevices = "/sys/bus/pci/devices");
    ~GpuSampler();
    [[nodiscard]] GpuPercentages read(VramReadings& vram, const TrackingSources& sources);

  private:
    struct Nvidia;
    struct Device;
    std::unique_ptr<Nvidia> nvidia_;
    std::vector<Device> devices_;
};
} // namespace procglass
