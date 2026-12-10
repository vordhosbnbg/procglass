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
    io_.bind(devices_);
    thermal_.bind(devices_);
    const auto defaults = resolveGraphs({}, devices_);
    tracking_ = defaults.tracking;
    for (const auto& row : std::span(defaults.rows).first(defaults.count)) {
        if (row.resource == Resource::disk)
            defaultDisk_ = row.slot;
        if (row.resource == Resource::network)
            defaultInterface_ = row.slot;
    }
}

std::optional<DeviceCounters> HardwareSampler::readDisk() const {
    return io_.disk(defaultDisk_);
}

HardwareReading HardwareSampler::read(Temperatures* temperatures) {
    HardwareReading reading;
    reading.gpu = gpus_.read(reading.vram, tracking_, temperatures);
    if (temperatures && tracking_.cpuDetails)
        temperatures->cpu = thermal_.readCpu();
    if (tracking_.ram) {
        reading.memory = readRows("/proc/meminfo", memoryReading);
        reading.memoryStall = readRows("/proc/pressure/memory", pressureMicros);
    }
    if (tracking_.cpuDetails)
        reading.cpuStall = readRows("/proc/pressure/cpu", pressureMicros);
    if (tracking_.disks.any())
        reading.ioStall = readRows("/proc/pressure/io", pressureMicros);
    io_.read(tracking_, reading.disks, reading.interfaces);
    if (defaultDisk_ < reading.disks.size())
        reading.disk = reading.disks[defaultDisk_];
    if (defaultInterface_ < reading.interfaces.size())
        reading.network = reading.interfaces[defaultInterface_];
    return reading;
}

void HardwareSampler::readDiskTemperatures(const HardwareReading& hardware, Temperatures& temperatures) {
    thermal_.readDisks(tracking_, hardware.disks, temperatures);
}

void HardwareReading::retainSources(const TrackingSources& sources, unsigned primaryDisk, unsigned primaryInterface) {
    for (std::size_t i = 0; i < disks.size(); ++i) {
        if (!sources.disks[i])
            disks[i].reset();
        if (!sources.interfaces[i])
            interfaces[i].reset();
    }
    if (primaryDisk >= disks.size() || !sources.disks[primaryDisk])
        disk.reset();
    if (primaryInterface >= interfaces.size() || !sources.interfaces[primaryInterface])
        network.reset();
    for (std::size_t i = 0; i < vram.size(); ++i) {
        if (!sources.gpuBusy[i])
            gpu.percent[i] = GpuPercentages::missing;
        if (!sources.vram[i])
            vram[i] = {};
    }
    if (!sources.ram) {
        memory.reset();
        memoryStall.reset();
    }
    if (!sources.cpuDetails)
        cpuStall.reset();
    if (sources.disks.none())
        ioStall.reset();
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
