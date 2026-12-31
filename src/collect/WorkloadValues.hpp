#pragma once
#include "core/GraphLayout.hpp"
#include "core/ProcessKey.hpp"
#include "core/WorkloadHistory.hpp"
#include <cmath>

namespace procglass {
struct ProcessIo {
    std::uint64_t readBytes{}, writtenBytes{};
};
// Validated storage charges since the preceding process scan, across all disks.
// Neither generic process I/O nor physical device transfers belong here.
struct ProcessDiskCharge {
    ProcessKey key;
    ProcessIo delta;
};
struct NetworkCounters {
    std::uint64_t received{}, sent{};
    bool operator==(const NetworkCounters&) const = default;
};
struct NetworkTotal {
    ProcessKey key;
    NetworkCounters bytes;
};
struct NetworkObservation {
    Milliseconds boot{}, awake{};
    std::span<const NetworkTotal> totals; // Sorted by lifetime, including measured zeroes.
    unsigned denied{}, missing{};
    // Signaled handles observed during this read, sorted by lifetime and
    // disjoint from totals. Never carry them into the next baseline.
    std::span<const NetworkTotal> exits{};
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
    // The source verified that this lifetime began strictly between these two scans.
    bool cpuFromBirth{};
    std::optional<std::uint64_t> cpuCycles{};
    std::optional<std::uint64_t> swapBytes{};
};
struct ProcessExit {
    ProcessKey key;
    std::uint64_t cpuTicks{};
    std::optional<std::uint64_t> cpuCycles{};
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
    // NVML framebuffer activity is a percentage, independent of VRAM residency.
    std::uint8_t memoryPercent{GpuPercentages::missing};
    double amount{};
    GpuClientAmount() = default;
    GpuClientAmount(unsigned pid, double amount, std::uint8_t memory = GpuPercentages::missing)
        : pid(pid), memoryPercent(memory), amount(amount) {}
};
struct GpuUsagePoint {
    Microseconds time;
    GpuClientAmount client;
};
struct GpuUsageBatch {
    // The driver can report one usable field even when the other is unsupported.
    // Merge duplicate PID/timestamp records field by field after sorting.
    void append(Microseconds time, unsigned pid, unsigned sm, unsigned memory) {
        if (sm > 100 && memory > 100) {
            ++omitted;
            return;
        }
        if (points.empty() || points.back().time != time || points.back().client.pid != pid)
            points.push_back({time, {pid, noReading}});
        auto& client = points.back().client;
        if (sm <= 100)
            client.amount = std::fmax(client.amount, sm / 100.);
        if (memory <= 100 && (client.memoryPercent == GpuPercentages::missing || memory > client.memoryPercent))
            client.memoryPercent = static_cast<std::uint8_t>(memory);
    }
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
