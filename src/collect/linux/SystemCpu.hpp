#pragma once

#include <cstdint>
#include <expected>
#include <iosfwd>
#include <optional>
#include <string>

namespace procglass {

struct CpuCounters {
    std::uint64_t busyTicks;
    std::uint64_t idleTicks;
    std::uint64_t stealTicks{};
};

[[nodiscard]] std::expected<CpuCounters, std::string> readCpuCounters(std::istream& stat);
[[nodiscard]] std::expected<CpuCounters, std::string> readSystemCpu();
[[nodiscard]] std::optional<double> cpuBusyFraction(CpuCounters before, CpuCounters after);

} // namespace procglass
