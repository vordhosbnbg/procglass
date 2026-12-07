#include "collect/linux/HardwareSampler.hpp"
#include "collect/linux/DeviceDiscovery.hpp"

#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <limits>
#include <unistd.h>

namespace procglass {
namespace {
namespace fs = std::filesystem;
using Text = std::string_view;

template <class Parse> auto readRows(const char* path, Parse parse) -> decltype(parse(Text{})) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return {};
    std::array<char, 8192> storage;
    std::size_t used = 0;
    decltype(parse(Text{})) result;
    while (!result) {
        const auto count = ::read(fd, storage.data() + used, storage.size() - used);
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            break;
        used += static_cast<std::size_t>(count);
        if (count == 0) {
            result = parse(Text(storage.data(), used));
            break;
        }
        if (used == storage.size()) {
            const Text rows(storage.data(), used);
            const auto newline = rows.rfind('\n');
            if (newline == Text::npos)
                break;
            result = parse(rows.substr(0, newline + 1));
            used -= newline + 1;
            std::memmove(storage.data(), storage.data() + newline + 1, used);
        }
    }
    close(fd);
    return result;
}

std::optional<std::uint64_t> readIdentity(const std::string& path) {
    return readRows(path.c_str(), [](Text field) -> std::optional<std::uint64_t> {
        if (field.ends_with('\n'))
            field.remove_suffix(1);
        std::uint64_t value{};
        const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), value);
        if (error != std::errc{} || end != field.data() + field.size())
            return {};
        return value;
    });
}

std::string selectDevice(const char* overrideKey, const char* directory) {
    if (const char* value = std::getenv(overrideKey)) {
        const Text name(value);
        return !name.empty() && name.size() <= 255 && name != "." && name != ".." && !name.contains('/')
                   ? std::string(name)
                   : std::string{};
    }
    // A stable physical default. An explicit name can also select a partition or a virtual interface.
    std::error_code error;
    std::string selected;
    for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        std::error_code probe;
        if (!fs::exists(it->path() / "device", probe))
            continue;
        const auto name = it->path().filename().string();
        if (selected.empty() || name < selected)
            selected = name;
    }
    return selected;
}
} // namespace

HardwareSampler::HardwareSampler()
    : devices_{selectDevice("PROCGLASS_DISK", "/sys/block"), selectDevice("PROCGLASS_INTERFACE", "/sys/class/net")},
      gpus_(devices_.gpus) {
    discoverIoDevices(devices_);
    if (!devices_.disk.empty()) {
        auto base = "/sys/class/block/" + devices_.disk + "/";
        std::error_code error;
        diskGenerationPath_ = base + (fs::exists(base + "partition", error) ? "../diskseq" : "diskseq");
    }
    if (!devices_.network.empty())
        interfaceIndexPath_ = "/sys/class/net/" + devices_.network + "/ifindex";
}

std::optional<DeviceCounters> HardwareSampler::readDisk() const {
    if (diskGenerationPath_.empty())
        return {};
    const auto generation = readIdentity(diskGenerationPath_);
    auto counters = readRows("/proc/diskstats", [&](Text rows) { return diskCounters(rows, devices_.disk); });
    if (generation != readIdentity(diskGenerationPath_))
        return {};
    if (counters)
        counters->generation = generation.value_or(0);
    return counters;
}

HardwareReading HardwareSampler::read() {
    HardwareReading reading;
    reading.gpu = gpus_.read(reading.vram);
    reading.memory = readRows("/proc/meminfo", memoryReading);
    reading.cpuStall = readRows("/proc/pressure/cpu", pressureMicros);
    reading.memoryStall = readRows("/proc/pressure/memory", pressureMicros);
    reading.ioStall = readRows("/proc/pressure/io", pressureMicros);
    reading.disk = readDisk();
    if (!interfaceIndexPath_.empty()) {
        if (const auto index = readIdentity(interfaceIndexPath_);
            index && *index <= std::numeric_limits<std::uint32_t>::max()) {
            reading.network = readRows("/proc/net/dev", [&](Text rows) {
                return networkCounters(rows, devices_.network, static_cast<std::uint32_t>(*index));
            });
            if (index != readIdentity(interfaceIndexPath_))
                reading.network.reset();
        }
    }
    return reading;
}

HardwareInterval hardwareInterval(Milliseconds begin, Milliseconds end, const HardwareReading& before,
                                  const HardwareReading& after) {
    HardwareInterval interval{begin, end, {}};
    // Driver utilization is a sampled gauge. Hold the observed start reading only across a valid pair.
    for (std::size_t i = 0; i < GpuPercentages::capacity; ++i)
        if (after.gpu.percent[i] <= 100)
            interval.gpu.percent[i] = before.gpu.percent[i];
    auto& values = interval.measured;
    if (before.memory && after.memory) {
        const auto& start = *before.memory;
        const auto& finish = *after.memory;
        if (start.availableBytes <= start.totalBytes && finish.availableBytes <= finish.totalBytes) {
            values[Metric::usedRam] = start.totalBytes - start.availableBytes;
            interval.usedRamAtEnd = finish.totalBytes - finish.availableBytes;
        }
        values[Metric::available] = before.memory->availableBytes;
        values[Metric::residentAnon] = before.memory->anonymousResidentBytes;
        values[Metric::ramTotal] = before.memory->totalBytes;
        interval.availableAtEnd = after.memory->availableBytes;
        interval.residentAtEnd = after.memory->anonymousResidentBytes;
    }
    const auto elapsed = end - begin;
    auto rates = [&](const auto& a, const auto& b, unsigned bytes, Metric input, Metric output) {
        if (a && b)
            if (auto rate = transferRates(*a, *b, elapsed, bytes)) {
                values[input] = rate->readBytesPerSecond;
                values[output] = rate->writtenBytesPerSecond;
            }
    };
    rates(before.disk, after.disk, 512, Metric::diskRead, Metric::diskWrite);
    rates(before.network, after.network, 1, Metric::receive, Metric::transmit);
    auto pressure = [&](const auto& a, const auto& b, Metric metric) {
        if (a && b)
            values[metric] = stallFraction(*a, *b, elapsed).value_or(noReading);
    };
    pressure(before.cpuStall, after.cpuStall, Metric::cpuStall);
    pressure(before.memoryStall, after.memoryStall, Metric::memoryStall);
    pressure(before.ioStall, after.ioStall, Metric::ioStall);
    return interval;
}
} // namespace procglass
