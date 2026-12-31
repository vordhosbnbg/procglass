#pragma once
#include "core/GraphLayout.hpp"
#include <cstdint>

namespace procglass {
struct CpuCounters {
    std::uint64_t busyTicks;
    std::uint64_t idleTicks;
    std::uint64_t stealTicks{};
};

// Indexed by stable logical CPU position. A disengaged entry is offline.
using LogicalCpuCounters = std::vector<std::optional<CpuCounters>>;
struct SwapReading {
    std::uint64_t totalBytes, usedBytes;
};
struct MemoryReading {
    std::uint64_t totalBytes;
    std::uint64_t availableBytes;
    // Optional: Windows physical-memory status has no equivalent anonymous-residency field.
    std::optional<std::uint64_t> anonymousResidentBytes;
    std::optional<SwapReading> swap{};
};

// Cumulative transfers are always bytes. Platform readers normalize their native units.
struct DeviceCounters {
    std::uint64_t identity;
    std::uint64_t read;
    std::uint64_t written;
    std::uint64_t generation{};
    std::optional<unsigned> outstanding{};
};

struct TransferRates {
    double readBytesPerSecond;
    double writtenBytesPerSecond;
    float outstanding{static_cast<float>(noReading)}, outstandingAtEnd{static_cast<float>(noReading)};
};

using IoCounters = std::array<std::optional<DeviceCounters>, DeviceNames::maxIoDevices>;
struct HardwareReading {
    void retainSources(const TrackingSources& sources, unsigned primaryDisk, unsigned primaryInterface);
    GpuPercentages gpu;
    std::array<std::optional<GpuActivity>, GpuPercentages::capacity> activity;
    VramReadings vram;
    IoCounters disks, interfaces;
    std::optional<MemoryReading> memory;
    std::optional<DeviceCounters> disk, network, swapIo;
    std::optional<std::uint64_t> cpuStall, memoryStall, ioStall;
    std::optional<bool> lowMemory{};
};

[[nodiscard]] std::optional<double> cpuBusyFraction(CpuCounters before, CpuCounters after);
[[nodiscard]] std::optional<TransferRates> transferRates(DeviceCounters before, DeviceCounters after,
                                                         std::chrono::milliseconds elapsed);
[[nodiscard]] std::optional<double> stallFraction(std::uint64_t before, std::uint64_t after,
                                                  std::chrono::milliseconds elapsed);

[[nodiscard]] HardwareInterval hardwareInterval(Milliseconds begin, Milliseconds end, const HardwareReading& before,
                                                const HardwareReading& after);
} // namespace procglass
