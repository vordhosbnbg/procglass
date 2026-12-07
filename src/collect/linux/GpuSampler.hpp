#pragma once
#include "core/GraphLayout.hpp"
#include <filesystem>
#include <memory>

namespace procglass {
struct GpuClientReading {
    unsigned pid{};
    double busy{noReading}, bytes{noReading};
};
// A scan owns at most 2,048 clients per adapter. Empty successful queries represent measured idle.
struct AdapterClients {
    static constexpr unsigned limit = 2048;
    std::vector<GpuClientReading> clients;
    bool busyAvailable{}, memoryAvailable{};
};
using GpuClientScan = std::array<AdapterClients, GpuPercentages::capacity>;

class GpuSampler {
  public:
    explicit GpuSampler(std::vector<GpuAdapter>& adapters,
                        const std::filesystem::path& pciDevices = "/sys/bus/pci/devices");
    ~GpuSampler();
    [[nodiscard]] GpuPercentages read(VramReadings& vram, const TrackingSources& sources);

    void readClients(const TrackingSources& sources, GpuClientScan& output);

  private:
    struct Nvidia;
    struct Device;
    std::unique_ptr<Nvidia> nvidia_;
    std::vector<Device> devices_;
};
} // namespace procglass
