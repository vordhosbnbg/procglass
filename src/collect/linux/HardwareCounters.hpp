#pragma once

#include "collect/CounterValues.hpp"
#include <cstdint>
#include <optional>
#include <string_view>

namespace procglass {

// diskstats returns sectors; net/dev returns bytes. Select one named device at a time.
[[nodiscard]] std::optional<DeviceCounters> diskStatCounters(std::string_view stats, std::uint64_t identity);
[[nodiscard]] std::optional<DeviceCounters> diskCounters(std::string_view rows, std::string_view device);
[[nodiscard]] std::optional<DeviceCounters> networkCounters(std::string_view rows, std::string_view interfaceName,
                                                            std::uint32_t ifindex);
[[nodiscard]] std::optional<MemoryReading> memoryReading(std::string_view meminfo);
[[nodiscard]] std::optional<std::uint64_t> pressureMicros(std::string_view rows);

} // namespace procglass
