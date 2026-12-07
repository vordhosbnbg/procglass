#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace procglass {

struct MemoryReading {
    std::uint64_t totalBytes;
    std::uint64_t availableBytes;
    std::uint64_t anonymousResidentBytes;
};

struct DeviceCounters {
    std::uint64_t identity;
    std::uint64_t read;
    std::uint64_t written;
    std::uint64_t generation{};
};

struct TransferRates {
    double readBytesPerSecond;
    double writtenBytesPerSecond;
};

// diskstats returns sectors; net/dev returns bytes. Select one named device at a time.
[[nodiscard]] std::optional<DeviceCounters> diskStatCounters(std::string_view stats, std::uint64_t identity);
[[nodiscard]] std::optional<DeviceCounters> diskCounters(std::string_view rows, std::string_view device);
[[nodiscard]] std::optional<DeviceCounters> networkCounters(std::string_view rows, std::string_view interfaceName,
                                                            std::uint32_t ifindex);
[[nodiscard]] std::optional<MemoryReading> memoryReading(std::string_view meminfo);
[[nodiscard]] std::optional<std::uint64_t> pressureMicros(std::string_view rows);
[[nodiscard]] std::optional<TransferRates> transferRates(DeviceCounters before, DeviceCounters after,
                                                         std::chrono::milliseconds elapsed, unsigned bytesPerUnit);
[[nodiscard]] std::optional<double> stallFraction(std::uint64_t before, std::uint64_t after,
                                                  std::chrono::milliseconds elapsed);

} // namespace procglass
