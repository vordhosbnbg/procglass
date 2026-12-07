#pragma once

#include <cstdint>
#include <expected>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace procglass {

struct CpuCounters {
    std::uint64_t busyTicks;
    std::uint64_t idleTicks;
    std::uint64_t stealTicks{};
};

[[nodiscard]] std::expected<CpuCounters, std::string> readCpuCounters(std::istream& stat);
// Indexed by kernel CPU number. A disengaged entry is offline.
using LogicalCpuCounters = std::vector<std::optional<CpuCounters>>;
[[nodiscard]] std::expected<CpuCounters, std::string> readSystemCpu(LogicalCpuCounters* logical = nullptr,
                                                                    const char* path = "/proc/stat");
[[nodiscard]] std::optional<double> cpuBusyFraction(CpuCounters before, CpuCounters after);

} // namespace procglass
