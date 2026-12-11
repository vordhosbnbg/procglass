#pragma once
#include "core/GraphLayout.hpp"
#include "core/ProcessKey.hpp"
#include "core/WorkloadHistory.hpp"

namespace procglass {
struct ProcessIo {
    std::uint64_t readBytes{}, writtenBytes{};
};
struct ProcessObservation {
    static constexpr unsigned limit = 2048;
    ProcessKey key;
    std::uint32_t parent{}, group{}, session{};
    std::int64_t terminal{};
    std::uint64_t cpuTicks{};
    std::optional<std::uint64_t> residentBytes;
    std::optional<ProcessIo> io;
    // UTF-8. Windows readers normalize executable separators to '/', leaving arguments unchanged.
    std::string command, executable, arguments, cgroup;
    bool executableClipped{}, argumentsClipped{};
    std::optional<std::uint64_t> cpuNanoseconds;
    std::uint64_t cgroupId{};
    std::optional<std::chrono::milliseconds> invocationObserved;
    // Explicit policy inputs for platforms without POSIX sessions or process groups.
    std::optional<LaneBoundary> laneBoundary;
};
struct TrackedDisk {
    unsigned slot{};
    std::uint64_t identity{}, generation{};
    bool operator==(const TrackedDisk&) const = default;
};
struct GroupDiskIo {
    unsigned slot{};
    ProcessIo io;
};
struct CgroupObservation {
    static constexpr unsigned limit = 1024;
    std::uint64_t id{}, parent{};
    std::string path;
    std::optional<std::uint64_t> cpuMicros;
    std::optional<ProcessIo> deviceIo;
    std::vector<GroupDiskIo> otherDisks{};
};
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

} // namespace procglass
