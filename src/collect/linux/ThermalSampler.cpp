#include "collect/linux/ThermalSampler.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <utility>

namespace procglass {
namespace {
namespace fs = std::filesystem;

std::string_view sensorText(const fs::path& path, std::span<char> buffer) {
    const auto text = proc::readFile(AT_FDCWD, path.c_str(), buffer);
    if (!text || text->clipped)
        return {};
    auto value = text->text;
    while (value.ends_with('\n') || value.ends_with('\r'))
        value.remove_suffix(1);
    return value;
}

std::vector<fs::path> cpuInputs(const fs::path& sensor, bool amd) {
    std::vector<fs::path> cores;
    std::array<char, 128> buffer;
    for (unsigned index = 1; index <= 64; ++index) {
        const auto channel = "temp" + std::to_string(index);
        const auto input = sensor / (channel + "_input");
        if (access(input.c_str(), R_OK) != 0)
            continue;
        const auto label = sensorText(sensor / (channel + "_label"), buffer);
        if (amd ? label == "Tdie" : label.starts_with("Package id "))
            return {input};
        if (amd ? label == "Tctl" : label.starts_with("Core "))
            cores.push_back(input);
    }
    if (cores.empty()) {
        const auto input = sensor / "temp1_input";
        if (access(input.c_str(), R_OK) == 0)
            cores.push_back(input);
    }
    return cores;
}

float parseTemperature(std::string_view text) {
    const auto value = proc::number<int>(proc::field(text));
    return value && proc::field(text).empty() && *value >= -273150 && *value <= 250000 ? *value / 1000.f : noReading;
}
} // namespace

float readTemperature(const std::filesystem::path& input) {
    std::array<char, 32> buffer;
    return input.empty() ? noReading : parseTemperature(sensorText(input, buffer));
}

ThermalSampler::PackageSensor::PackageSensor(const fs::path& input) : fd(open(input.c_str(), O_RDONLY | O_CLOEXEC)) {}
ThermalSampler::PackageSensor::PackageSensor(PackageSensor&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
ThermalSampler::PackageSensor::~PackageSensor() {
    if (fd >= 0)
        close(fd);
}

std::filesystem::path findTemperature(const std::filesystem::path& device, std::string_view driver) {
    std::array<char, 64> buffer;
    // Drivers expose either device/hwmon/hwmonN or device/hwmonN.
    for (const auto& parent : {device / "hwmon", device}) {
        std::error_code error;
        for (fs::directory_iterator it(parent, error), end; !error && it != end; it.increment(error)) {
            if (!it->path().filename().native().starts_with("hwmon"))
                continue;
            if (sensorText(it->path() / "name", buffer) == driver) {
                const auto input = it->path() / "temp1_input";
                if (access(input.c_str(), R_OK) == 0)
                    return input;
            }
        }
    }
    return {};
}

void ThermalSampler::bind(const DeviceNames& devices, const std::filesystem::path& sysClass) {
    packages_.clear();
    cpu_.clear();
    disks_ = {};
    std::error_code error;
    std::array<char, 64> buffer;
    std::size_t intelPackages = 0;
    bool amdCpu = false;
    for (fs::directory_iterator it(sysClass / "hwmon", error), end; !error && it != end; it.increment(error)) {
        const auto driver = sensorText(it->path() / "name", buffer);
        if (driver != "coretemp" && driver != "k10temp")
            continue;
        auto inputs = cpuInputs(it->path(), driver == "k10temp");
        intelPackages += driver == "coretemp" && !inputs.empty();
        amdCpu |= driver == "k10temp" && !inputs.empty();
        for (auto& input : inputs)
            if (cpu_.size() < cpuSensorLimit)
                cpu_.push_back(std::move(input));
    }
    if (!amdCpu) {
        for (fs::directory_iterator it(sysClass / "thermal", error), end; !error && it != end; it.increment(error)) {
            if (!it->path().filename().native().starts_with("thermal_zone") ||
                sensorText(it->path() / "type", buffer) != "x86_pkg_temp")
                continue;
            PackageSensor sensor(it->path() / "temp");
            if (sensor.fd >= 0 && packages_.size() < cpuSensorLimit)
                packages_.push_back(std::move(sensor));
        }
        if (packages_.size() < intelPackages)
            packages_.clear(); // A partial set could hide the hottest package.
    }
    for (std::size_t i = 0; i < std::min(disks_.size(), devices.disks.size()); ++i) {
        if (devices.disks[i].kind != DeviceKind::disk)
            continue;
        const auto device = sysClass / "block" / devices.disks[i].name / "device";
        auto& disk = disks_[i];
        disk.input = findTemperature(device, "nvme");
        if (!disk.input.empty())
            disk.power = device / "power/runtime_status";
        if (disk.input.empty()) {
            disk.input = findTemperature(device, "drivetemp");
            disk.ata = !disk.input.empty();
        }
    }
}

float ThermalSampler::readCpu() const {
    float hottest = noReading;
    if (!packages_.empty()) {
        std::array<char, 32> buffer;
        bool complete = true;
        for (const auto& sensor : packages_) {
            // Offset zero asks sysfs for a fresh reading without reopening the file.
            const auto size = pread(sensor.fd, buffer.data(), buffer.size(), 0);
            const float value = size > 0 && static_cast<std::size_t>(size) < buffer.size()
                                    ? parseTemperature({buffer.data(), static_cast<std::size_t>(size)})
                                    : noReading;
            hottest = std::fmax(hottest, value);
            complete &= std::isfinite(value);
        }
        if (complete)
            return hottest;
    }
    for (const auto& input : cpu_)
        hottest = std::fmax(hottest, readTemperature(input));
    return hottest;
}

void ThermalSampler::readDisks(const TrackingSources& sources, const IoCounters& disks, Temperatures& result) {
    for (std::size_t i = 0; i < disks_.size(); ++i) {
        auto& sensor = disks_[i];
        if (sensor.input.empty() || !sources.disks[i] || !disks[i]) {
            sensor.previous.reset();
            continue;
        }
        const auto& now = *disks[i];
        const auto& old = sensor.previous;
        // ATA health queries can reset a drive's spin-down timer. Poll after observed I/O.
        const bool active = old && old->identity == now.identity && old->generation == now.generation &&
                            (now.read > old->read || now.written > old->written);
        sensor.previous = now;
        if (sensor.ata && !active)
            continue;
        if (!sensor.power.empty()) {
            std::array<char, 32> buffer;
            const auto state = sensorText(sensor.power, buffer);
            if (state == "suspended" || state == "suspending" || state == "resuming")
                continue;
        }
        result.disks[i] = readTemperature(sensor.input);
    }
}
} // namespace procglass
