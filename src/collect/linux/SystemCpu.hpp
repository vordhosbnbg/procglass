#pragma once

#include "collect/CounterValues.hpp"
#include <expected>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace procglass {

[[nodiscard]] std::expected<CpuCounters, std::string> readCpuCounters(std::istream& stat);
[[nodiscard]] std::expected<CpuCounters, std::string> readSystemCpu(LogicalCpuCounters* logical = nullptr,
                                                                    const char* path = "/proc/stat");

} // namespace procglass
