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

struct GpuClientAmount {
    unsigned pid{};
    double amount{};
};
struct GpuUsagePoint {
    Microseconds time;
    GpuClientAmount client;
};
struct GpuUsageBatch {
    std::vector<GpuUsagePoint> points;
    std::optional<Microseconds> gap;
    unsigned omitted{};
};
struct GpuMemorySnapshot {
    std::vector<GpuClientAmount> clients;
    std::optional<Microseconds> time;
    unsigned omitted{};
    bool available{}, complete{};
};
using GpuUsageBatches = std::array<GpuUsageBatch, GpuPercentages::capacity>;
using GpuMemorySnapshots = std::array<GpuMemorySnapshot, GpuPercentages::capacity>;

class GpuSampler {
  public:
    explicit GpuSampler(std::vector<GpuAdapter>& adapters,
                        const std::filesystem::path& pciDevices = "/sys/bus/pci/devices");
    ~GpuSampler();
    [[nodiscard]] GpuPercentages read(VramReadings& vram, const TrackingSources& sources,
                                      Temperatures* temperatures = nullptr);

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
