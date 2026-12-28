#pragma once
#include "core/HardwareHistory.hpp"
#include <bitset>

namespace procglass {
struct GraphSpec {
    Resource resource{};
    // Empty binds to the startup disk/interface or the overview GPU selector.
    std::string device;
    bool operator==(const GraphSpec&) const = default;
};
struct GraphLayout {
    static constexpr std::size_t limit = 32;
    std::optional<std::vector<GraphSpec>> rows;
    bool operator==(const GraphLayout&) const = default;
};
inline constexpr std::array defaultGraphOrder{Resource::cpu,  Resource::memory, Resource::gpu,
                                              Resource::vram, Resource::disk,   Resource::network};
constexpr const char* resourceLabel(Resource resource) {
    constexpr std::array labels{"CPU", "RAM", "Disk", "Network", "GPU", "VRAM"};
    return labels[static_cast<unsigned>(resource)];
}
inline constexpr unsigned missingDevice = UINT16_MAX;
struct GraphRow {
    Resource resource{};
    unsigned slot{missingDevice};
    bool followsAdapter{};
    GpuMonitor monitor{};
    unsigned maxClockMHz{};
    void bindAdapter(unsigned index, const GpuAdapter& adapter) {
        slot = index;
        monitor = adapter.monitor;
        maxClockMHz = adapter.maxClockMHz;
    }
    [[nodiscard]] bool showsBuffers() const {
        return resource == Resource::vram && monitor != GpuMonitor::standard;
    }
    [[nodiscard]] const char* label() const {
        return showsBuffers() ? "GPU RAM" : resourceLabel(resource);
    }
    [[nodiscard]] bool showsActivity() const {
        return resource == Resource::gpu && monitor != GpuMonitor::standard;
    }
};
struct TrackingSources {
    bool cpuDetails{}, ram{};
    std::bitset<DeviceNames::maxIoDevices> disks, interfaces;
    std::bitset<GpuPercentages::capacity> gpuBusy, vram;
    void intersect(const TrackingSources& other) {
        cpuDetails &= other.cpuDetails;
        ram &= other.ram;
        disks &= other.disks;
        interfaces &= other.interfaces;
        gpuBusy &= other.gpuBusy;
        vram &= other.vram;
    }
    bool operator==(const TrackingSources&) const = default;
};
struct ResolvedGraphs {
    std::array<GraphRow, GraphLayout::limit> rows{};
    unsigned count{};
    TrackingSources tracking;
};
[[nodiscard]] ResolvedGraphs resolveGraphs(const GraphLayout& layout, const DeviceNames& devices,
                                           unsigned adapter = missingDevice);
} // namespace procglass
