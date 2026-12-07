#include "collect/linux/SystemCpu.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <istream>
#include <limits>
#include <string_view>
#include <unistd.h>

namespace procglass {
namespace {
std::expected<CpuCounters, std::string> parseCpuRow(std::string_view row) {
    constexpr std::string_view whitespace = " \t\r\v\f";
    auto nextField = [&]() {
        row.remove_prefix(std::min(row.find_first_not_of(whitespace), row.size()));
        const auto length = std::min(row.find_first_of(whitespace), row.size());
        const auto field = row.substr(0, length);
        row.remove_prefix(length);
        return field;
    };
    if (nextField() != "cpu")
        return std::unexpected("Missing aggregate cpu row in /proc/stat");
    CpuCounters counters{};
    int index = 0;
    for (; index < 8; ++index) {
        const auto field = nextField();
        if (field.empty())
            break;
        std::uint64_t ticks{};
        const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), ticks);
        auto& sum = (index == 3 || index == 4) ? counters.idleTicks : counters.busyTicks;
        if (error != std::errc{} || end != field.data() + field.size() ||
            ticks > std::numeric_limits<std::uint64_t>::max() - sum)
            return std::unexpected("Invalid CPU tick count in /proc/stat");
        sum += ticks;
        if (index == 7)
            counters.stealTicks = ticks;
    }
    if (index < 4)
        return std::unexpected("Incomplete aggregate cpu row in /proc/stat");
    return counters;
}
} // namespace

std::expected<CpuCounters, std::string> readCpuCounters(std::istream& stat) {
    std::string row;
    std::getline(stat, row);
    return parseCpuRow(row);
}

std::expected<CpuCounters, std::string> readSystemCpu() {
    const int fd = open("/proc/stat", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return std::unexpected("Cannot open /proc/stat");
    std::array<char, 512> buffer;
    std::size_t used = 0;
    while (used < buffer.size()) {
        const auto n = read(fd, buffer.data() + used, buffer.size() - used);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        used += static_cast<std::size_t>(n);
        const std::string_view rows(buffer.data(), used);
        const auto newline = rows.find('\n');
        if (newline != rows.npos) {
            close(fd);
            return parseCpuRow(rows.substr(0, newline));
        }
    }
    close(fd);
    return std::unexpected("Cannot read complete aggregate cpu row in /proc/stat");
}

std::optional<double> cpuBusyFraction(CpuCounters before, CpuCounters after) {
    if (after.busyTicks < before.busyTicks || after.idleTicks < before.idleTicks) {
        return std::nullopt;
    }
    const auto busy = static_cast<double>(after.busyTicks - before.busyTicks);
    const auto idle = static_cast<double>(after.idleTicks - before.idleTicks);
    if (busy + idle == 0) {
        return std::nullopt;
    }
    return busy / (busy + idle);
}

} // namespace procglass
