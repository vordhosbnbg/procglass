#include "collect/linux/SystemCpu.hpp"

#include <charconv>
#include <fstream>
#include <limits>
#include <sstream>

namespace procglass {

std::expected<CpuCounters, std::string> readCpuCounters(std::istream& stat) {
    std::string line;
    std::getline(stat, line);
    std::istringstream row(line);
    std::string field;
    if (!(row >> field) || field != "cpu") {
        return std::unexpected("Missing aggregate cpu row in /proc/stat");
    }

    CpuCounters counters{};
    int index = 0;
    // user, nice, system, idle, iowait, irq, softirq, steal. Guest time is already in user/nice.
    while (index < 8 && row >> field) {
        std::uint64_t ticks = 0;
        const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), ticks);
        auto& sum = (index == 3 || index == 4) ? counters.idleTicks : counters.busyTicks;
        if (error != std::errc{} || end != field.data() + field.size() ||
            ticks > std::numeric_limits<std::uint64_t>::max() - sum) {
            return std::unexpected("Invalid CPU tick count in /proc/stat");
        }
        sum += ticks;
        ++index;
    }
    if (index < 4) {
        return std::unexpected("Incomplete aggregate cpu row in /proc/stat");
    }
    return counters;
}

std::expected<CpuCounters, std::string> readSystemCpu() {
    std::ifstream stat("/proc/stat");
    if (!stat) {
        return std::unexpected("Cannot open /proc/stat");
    }
    return readCpuCounters(stat);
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
