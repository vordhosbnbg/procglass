#include "collect/linux/HardwareCounters.hpp"

#include <algorithm>
#include <charconv>
#include <limits>

namespace procglass {
namespace {
std::string_view takeLine(std::string_view& rows) {
    const auto end = rows.find('\n');
    const auto line = rows.substr(0, end);
    rows.remove_prefix(end == std::string_view::npos ? rows.size() : end + 1);
    return line;
}

std::string_view takeField(std::string_view& line) {
    constexpr std::string_view whitespace = " \t\r";
    line.remove_prefix(std::min(line.find_first_not_of(whitespace), line.size()));
    const auto length = std::min(line.find_first_of(whitespace), line.size());
    const auto field = line.substr(0, length);
    line.remove_prefix(length);
    return field;
}

std::optional<std::uint64_t> number(std::string_view field) {
    if (field.empty())
        return {};
    std::uint64_t value{};
    const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), value);
    if (error != std::errc{} || end != field.data() + field.size())
        return {};
    return value;
}

std::optional<DeviceCounters> transferFields(std::string_view line, std::uint64_t identity, int readIndex,
                                             int writtenIndex) {
    std::optional<std::uint64_t> read;
    for (int i = 0; i <= writtenIndex; ++i) {
        const auto value = number(takeField(line));
        if (!value)
            return {};
        if (i == readIndex)
            read = value;
        if (i == writtenIndex)
            return DeviceCounters{identity, *read, *value};
    }
    return {};
}
} // namespace

std::optional<DeviceCounters> diskStatCounters(std::string_view stats, std::uint64_t identity) {
    auto counters = transferFields(stats, identity, 2, 6);
    constexpr auto maxSectors = std::numeric_limits<std::uint64_t>::max() / 512;
    if (!counters || counters->read > maxSectors || counters->written > maxSectors)
        return {};
    counters->read *= 512;
    counters->written *= 512;
    return counters;
}
std::optional<DeviceCounters> diskCounters(std::string_view rows, std::string_view device) {
    while (!rows.empty()) {
        auto line = takeLine(rows);
        const auto major = takeField(line);
        const auto minor = takeField(line);
        if (takeField(line) != device || device.empty())
            continue;
        const auto high = number(major), low = number(minor);
        constexpr auto maxPart = std::numeric_limits<std::uint32_t>::max();
        if (!high || !low || *high > maxPart || *low > maxPart)
            return {};
        return diskStatCounters(line, (*high << 32) | *low);
    }
    return {};
}

std::optional<DeviceCounters> networkCounters(std::string_view rows, std::string_view interfaceName,
                                              std::uint32_t ifindex) {
    if (ifindex == 0 || interfaceName.empty())
        return {};
    while (!rows.empty()) {
        auto line = takeLine(rows);
        const auto delimiter = line.rfind(':');
        if (delimiter == std::string_view::npos)
            continue;
        auto name = line.substr(0, delimiter);
        if (takeField(name) == interfaceName && takeField(name).empty())
            return transferFields(line.substr(delimiter + 1), ifindex, 0, 8);
    }
    return {};
}

std::optional<MemoryReading> memoryReading(std::string_view rows) {
    std::optional<std::uint64_t> total, available, anon, swapTotal, swapFree;
    while (!rows.empty()) {
        auto line = takeLine(rows);
        const auto name = takeField(line);
        if (name == "SwapTotal:" || name == "SwapFree:") {
            const auto kib = number(takeField(line));
            if (kib && *kib <= std::numeric_limits<std::uint64_t>::max() / 1024 && takeField(line) == "kB")
                (name == "SwapTotal:" ? swapTotal : swapFree) = *kib * 1024;
            continue;
        }
        if (name != "MemTotal:" && name != "MemAvailable:" && name != "AnonPages:")
            continue;
        const auto kib = number(takeField(line));
        if (!kib || *kib > std::numeric_limits<std::uint64_t>::max() / 1024 || takeField(line) != "kB")
            return {};
        const auto bytes = *kib * 1024;
        if (name == "MemTotal:")
            total = bytes;
        else if (name == "MemAvailable:")
            available = bytes;
        else
            anon = bytes;
    }
    if (!total || !available || !anon || *total == 0 || *available > *total || *anon > *total)
        return {};
    MemoryReading result{*total, *available, *anon};
    if (swapTotal && swapFree && *swapFree <= *swapTotal)
        result.swap = SwapReading{*swapTotal, *swapTotal - *swapFree};
    return result;
}

std::optional<DeviceCounters> swapCounters(std::string_view vmstat, long pageSize) {
    if (pageSize <= 0)
        return {};
    std::optional<std::uint64_t> in, out;
    while (!vmstat.empty()) {
        auto line = takeLine(vmstat);
        const auto key = takeField(line);
        if (key != "pswpin" && key != "pswpout")
            continue;
        const auto pages = number(takeField(line));
        if (!pages || *pages > std::numeric_limits<std::uint64_t>::max() / pageSize)
            return {};
        (key == "pswpin" ? in : out) = *pages * pageSize;
        if (in && out)
            return DeviceCounters{0, *in, *out};
    }
    return {};
}

std::optional<std::uint64_t> pressureMicros(std::string_view rows) {
    while (!rows.empty()) {
        auto line = takeLine(rows);
        if (takeField(line) != "some")
            continue;
        while (!line.empty()) {
            auto field = takeField(line);
            if (field.starts_with("total="))
                return number(field.substr(6));
        }
    }
    return {};
}

} // namespace procglass
