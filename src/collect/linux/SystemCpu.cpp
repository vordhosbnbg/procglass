#include "collect/linux/SystemCpu.hpp"
#include "core/CpuStackHistory.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <istream>
#include <limits>
#include <string_view>
#include <unistd.h>

namespace procglass {
namespace {
std::expected<CpuCounters, std::string> parseCpuRow(std::string_view row, std::string_view name = "cpu") {
    constexpr std::string_view whitespace = " \t\r\v\f";
    auto nextField = [&]() {
        row.remove_prefix(std::min(row.find_first_not_of(whitespace), row.size()));
        const auto length = std::min(row.find_first_of(whitespace), row.size());
        const auto field = row.substr(0, length);
        row.remove_prefix(length);
        return field;
    };
    if (nextField() != name)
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
        return std::unexpected("Incomplete cpu row in /proc/stat");
    return counters;
}

class StatRows {
  public:
    explicit StatRows(const char* path) : fd_(open(path, O_RDONLY | O_CLOEXEC)) {}
    ~StatRows() {
        if (fd_ >= 0)
            close(fd_);
    }
    std::string_view next() {
        while (fd_ >= 0) {
            // The interrupt row following the CPUs can be much larger than this buffer.
            if (rest_.size() >= 3 && !rest_.starts_with("cpu")) {
                complete_ = true;
                break;
            }
            if (const auto end = rest_.find('\n'); end != rest_.npos) {
                const auto row = rest_.substr(0, end);
                rest_.remove_prefix(end + 1);
                return row;
            }
            const auto used = rest_.size();
            if (used == data_.size())
                break;
            if (used)
                std::memmove(data_.data(), rest_.data(), used);
            ssize_t n;
            do {
                n = read(fd_, data_.data() + used, data_.size() - used);
            } while (n < 0 && errno == EINTR);
            if (n <= 0) {
                complete_ = n == 0 && used == 0;
                break;
            }
            rest_ = {data_.data(), used + static_cast<std::size_t>(n)};
        }
        return {};
    }
    [[nodiscard]] bool complete() const {
        return complete_;
    }

  private:
    int fd_;
    std::array<char, 8192> data_;
    std::string_view rest_;
    bool complete_{};
};

bool storeLogicalRow(std::string_view row, LogicalCpuCounters& logical) {
    const auto name = row.substr(0, row.find_first_of(" \t"));
    if (!name.starts_with("cpu"))
        return false;
    const auto number = name.substr(3);
    unsigned id{};
    const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), id);
    if (error != std::errc{} || end != number.data() + number.size() || id >= CpuStackHistory::maxWidth)
        return false;
    const auto counters = parseCpuRow(row, name);
    if (!counters)
        return false;
    if (logical.size() <= id)
        logical.resize(id + 1);
    if (logical[id])
        return false;
    logical[id] = *counters;
    return true;
}
} // namespace

std::expected<CpuCounters, std::string> readCpuCounters(std::istream& stat) {
    std::string row;
    std::getline(stat, row);
    return parseCpuRow(row);
}

std::expected<CpuCounters, std::string> readSystemCpu(LogicalCpuCounters* logical, const char* path) {
    StatRows rows(path);
    if (logical)
        logical->clear();
    const auto aggregate = parseCpuRow(rows.next());
    if (aggregate && logical) {
        for (auto row = rows.next(); !row.empty(); row = rows.next())
            if (!storeLogicalRow(row, *logical))
                break;
        // A partial CPU set would change the stack denominator and invent load.
        if (!rows.complete())
            logical->clear();
    }
    return aggregate;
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
