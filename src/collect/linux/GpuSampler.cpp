#include "collect/linux/GpuSampler.hpp"
#include "collect/linux/IntelGpu.hpp"
#include "collect/linux/IntelMemory.hpp"
#include "collect/linux/NvmlLibrary.hpp"
#include "collect/linux/ProcFiles.hpp"
#include "collect/linux/ThermalSampler.hpp"
#include <bit>
#include <cmath>
#include <time.h>
#include <tuple>
#include <utility>

namespace procglass {
namespace {
namespace fs = std::filesystem;

std::string_view attribute(int dir, const char* name, std::span<char> buffer) {
    const auto text = proc::readFile(dir, name, buffer);
    if (!text || text->clipped)
        return {};
    auto value = text->text;
    if (value.ends_with('\n'))
        value.remove_suffix(1);
    return value;
}
bool asleep(int dir) {
    std::array<char, 32> buf;
    const auto state = attribute(dir, "power/runtime_status", buf);
    return state == "suspended" || state == "suspending" || state == "resuming";
}
struct Directory {
    int fd;
    explicit Directory(const fs::path& path) : fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY)) {}
    Directory(Directory&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~Directory() {
        if (fd >= 0)
            close(fd);
    }
};
} // namespace

// These stable C entry points come from the installed driver. The collector does
// not link the CUDA SDK or launch a command for each sample.
struct GpuSampler::Nvidia : nvml::Library {
    using DeviceHandle = nvml::DeviceHandle;
    using Utilization = nvml::Utilization;
    using Memory = nvml::Memory;
    struct Client {
        unsigned pid;
        unsigned long long bytes;
        unsigned gpuInstance, computeInstance;
    };
    struct ClientSample {
        unsigned pid;
        unsigned long long timestamp;
        unsigned sm, memory, encoder, decoder;
    };
    // nvmlFieldValue_t ABI. The temperature field uses the double member of nvmlValue_t.
    struct Field {
        unsigned id{}, scope{};
        long long timestamp{}, latency{};
        int type{}, status{};
        std::uint64_t value{};
    };
    struct Scratch {
        std::array<Client, AdapterClients::limit> memory;
        std::array<ClientSample, 4096> utilization;
    };
    std::unique_ptr<Scratch> scratch;
    int (*name)(DeviceHandle*, char*, unsigned) = symbol<decltype(name)>("nvmlDeviceGetName");
    int (*rates)(DeviceHandle*, Utilization*) = symbol<decltype(rates)>("nvmlDeviceGetUtilizationRates");
    int (*memory)(DeviceHandle*, Memory*) = symbol<decltype(memory)>("nvmlDeviceGetMemoryInfo_v2");
    int (*temperature)(DeviceHandle*, int, unsigned*) = symbol<decltype(temperature)>("nvmlDeviceGetTemperature");
    int (*fields)(DeviceHandle*, int, Field*) = symbol<decltype(fields)>("nvmlDeviceGetFieldValues");
    using Clients = int (*)(DeviceHandle*, unsigned*, Client*);
    Clients graphics = symbol<Clients>("nvmlDeviceGetGraphicsRunningProcesses_v3");
    Clients compute = symbol<Clients>("nvmlDeviceGetComputeRunningProcesses_v3");
    int (*utilization)(DeviceHandle*, ClientSample*, unsigned*,
                       unsigned long long) = symbol<decltype(utilization)>("nvmlDeviceGetProcessUtilization");
};
struct GpuSampler::Device {
    Directory directory;
    std::string bus;
    enum class Source { unavailable, sysfs, nvml } source;
    Nvidia::DeviceHandle* handle{};
    bool sysfsUsed, sysfsTotal;
    fs::path temperatureInput;
    unsigned long long cursor{};
    Microseconds lastWall{}, lastBoot{};
    bool legacyTemperature{};
    std::unique_ptr<IntelGpu> intel{};
};

GpuSampler::GpuSampler(std::vector<GpuAdapter>& adapters, const fs::path& pciDevices, const fs::path& events) {
    adapters.clear();
    std::array<char, 256> buf;
    std::error_code error;
    std::vector<fs::path> paths;
    for (fs::directory_iterator it(pciDevices, error), end; !error && it != end; it.increment(error)) {
        Directory dir(it->path());
        if (dir.fd >= 0 && attribute(dir.fd, "class", buf).starts_with("0x03"))
            paths.push_back(it->path());
    }
    std::ranges::sort(paths);
    if (paths.size() > GpuPercentages::capacity)
        paths.resize(GpuPercentages::capacity);
    for (const auto& path : paths) {
        Directory dir(path);
        if (dir.fd < 0)
            continue;
        const auto bus = path.filename().string();
        auto source = Device::Source::unavailable;
        Nvidia::DeviceHandle* handle{};
        const auto vendor = attribute(dir.fd, "vendor", buf);
        const bool intel = vendor == "0x8086";
        const bool amd = vendor == "0x1002";
        const char* maker = vendor == "0x10de"   ? "NVIDIA"
                            : vendor == "0x1002" ? "AMD"
                            : vendor == "0x8086" ? "Intel"
                                                 : "PCI";
        std::string model = std::string(maker) + " GPU";
        const bool nvidia = vendor == "0x10de";
        if (faccessat(dir.fd, "gpu_busy_percent", R_OK, 0) == 0) {
            source = Device::Source::sysfs;
            if (const auto product = attribute(dir.fd, "product_name", buf); !product.empty())
                model = product;
        } else if (nvidia && fs::read_symlink(path / "driver", error).filename() == "nvidia") {
            if (!nvidia_)
                nvidia_ = std::make_unique<Nvidia>();
            if (nvidia_->ready) {
                source = Device::Source::nvml;
                if (!asleep(dir.fd) && nvidia_->byBus(bus.c_str(), &handle) == 0 && nvidia_->name &&
                    nvidia_->name(handle, buf.data(), buf.size()) == 0)
                    model = buf.data();
            }
        }
        const bool sysfsUsed = faccessat(dir.fd, "mem_info_vram_used", R_OK, 0) == 0;
        const bool sysfsTotal = faccessat(dir.fd, "mem_info_vram_total", R_OK, 0) == 0;
        devices_.push_back({std::move(dir), bus, source, handle, sysfsUsed, sysfsTotal,
                            amd ? findTemperature(path, "amdgpu") : fs::path{}});
        adapters.push_back({model + " · " + bus,
                            source == Device::Source::sysfs || (source == Device::Source::nvml && nvidia_->rates),
                            bus});
        if (intel && source == Device::Source::unavailable) {
            devices_.back().intel = IntelGpu::discover(path, adapters.back(), events);
            if (devices_.back().intel && attribute(devices_.back().directory.fd, "device", buf) == "0x0412")
                adapters.back().label = "Intel HD Graphics 4600 · " + bus;
        }
    }
}
GpuSampler::~GpuSampler() = default;

namespace {
constexpr int nvmlInvalidArgument = 2, nvmlNotSupported = 3, nvmlNotFound = 6, nvmlInsufficientSize = 7,
              nvmlGpuLost = 15;
Microseconds bootTime() {
    timespec stamp{};
    clock_gettime(CLOCK_BOOTTIME, &stamp);
    return std::chrono::seconds(stamp.tv_sec) +
           std::chrono::duration_cast<Microseconds>(std::chrono::nanoseconds(stamp.tv_nsec));
}
} // namespace

bool GpuSampler::canProfile(std::size_t slot) const {
    return slot < devices_.size() && devices_[slot].source == Device::Source::nvml && devices_[slot].handle &&
           !asleep(devices_[slot].directory.fd);
}
bool GpuSampler::clientDevice(Device& device) {
    if (device.source != Device::Source::nvml || asleep(device.directory.fd))
        return false;
    if (!device.handle && nvidia_->byBus(device.bus.c_str(), &device.handle) != 0)
        return false;
    if (!nvidia_->scratch)
        nvidia_->scratch = std::make_unique<Nvidia::Scratch>();
    return true;
}

void GpuSampler::readClientUsage(const TrackingSources& sources, GpuUsageBatches& output) {
    using namespace std::chrono;
    for (std::size_t i = 0; i < devices_.size(); ++i) {
        auto& device = devices_[i];
        auto& out = output[i];
        out.points.clear();
        out.gap.reset();
        out.omitted = 0;
        if (!sources.gpuBusy[i]) {
            device.cursor = 0;
            continue;
        }
        const auto first = bootTime();
        const auto wall = duration_cast<Microseconds>(system_clock::now().time_since_epoch());
        const auto boot = first + (bootTime() - first) / 2;
        const auto wallDelta = wall - device.lastWall, bootDelta = boot - device.lastBoot;
        const bool timeChanged = abs(wallDelta - bootDelta) > 50ms || bootDelta > 8s;
        device.lastWall = wall;
        device.lastBoot = boot;
        if (!clientDevice(device) || !nvidia_->utilization) {
            device.cursor = 0;
            out.gap = boot;
            continue;
        }
        const auto now = static_cast<unsigned long long>(wall.count());
        if (!device.cursor || timeChanged) {
            device.cursor = now;
            out.gap = boot;
            continue;
        }
        auto& scratch = nvidia_->scratch->utilization;
        unsigned size = scratch.size();
        const auto status = nvidia_->utilization(device.handle, scratch.data(), &size, device.cursor);
        if (status == nvmlNotFound)
            continue;
        if (status != 0 || size > scratch.size()) {
            if (status == nvmlInsufficientSize || size > scratch.size())
                out.omitted = std::max(1u, size - std::min<unsigned>(size, scratch.size()));
            if (status == nvmlGpuLost)
                device.handle = nullptr;
            device.cursor = now;
            out.gap = boot;
            continue;
        }
        auto samples = std::span(scratch).first(size);
        std::ranges::sort(samples, [](const auto& a, const auto& b) {
            return std::tie(a.timestamp, a.pid) < std::tie(b.timestamp, b.pid);
        });
        const auto returned = static_cast<unsigned long long>(
            duration_cast<Microseconds>(system_clock::now().time_since_epoch()).count());
        auto cursor = device.cursor;
        for (const auto& record : samples) {
            if (record.timestamp <= device.cursor)
                continue;
            if (record.timestamp > returned) {
                ++out.omitted;
                continue;
            }
            cursor = std::max(cursor, record.timestamp);
            const auto time = boot - (wall - Microseconds(record.timestamp));
            out.append(time, record.pid, record.sm, record.memory);
        }
        device.cursor = cursor;
        if (out.points.empty() && out.omitted) {
            out.gap = boot;
            device.cursor = now;
        }
    }
}

void GpuSampler::readClientMemory(const TrackingSources& sources, GpuMemorySnapshots& output,
                                  std::span<const unsigned> drmPids) {
    for (std::size_t i = 0; i < devices_.size(); ++i) {
        auto& device = devices_[i];
        auto& out = output[i];
        out.clients.clear();
        out.time.reset();
        out.omitted = 0;
        out.available = out.complete = false;
        if (!sources.vram[i])
            continue;
        const auto begin = bootTime();
        if (device.intel) {
            if (!intelMemory_)
                intelMemory_ = std::make_unique<IntelMemory>();
            if (faccessat(device.directory.fd, "class", F_OK, 0) == 0)
                intelMemory_->sample(device.bus, out, drmPids);
            out.time = begin + (bootTime() - begin) / 2;
            continue;
        }
        if (!clientDevice(device)) {
            out.time = begin;
            continue;
        }
        unsigned successful = 0;
        auto& scratch = nvidia_->scratch->memory;
        for (auto query : {nvidia_->graphics, nvidia_->compute}) {
            if (!query)
                continue;
            unsigned size = scratch.size();
            const auto status = query(device.handle, &size, scratch.data());
            if (status != 0 || size > scratch.size()) {
                if (status == nvmlInsufficientSize || size > scratch.size())
                    out.omitted += std::max(1u, size - std::min<unsigned>(size, scratch.size()));
                if (status == nvmlGpuLost) {
                    device.handle = nullptr;
                    device.cursor = 0;
                    break;
                }
                continue;
            }
            ++successful;
            for (const auto& record : std::span(scratch).first(size)) {
                if (record.bytes == VramReading::missing) {
                    ++out.omitted;
                    continue;
                }
                const auto bytes = static_cast<double>(record.bytes);
                const auto at = std::ranges::lower_bound(out.clients, record.pid, {}, &GpuClientAmount::pid);
                if (at != out.clients.end() && at->pid == record.pid)
                    at->amount = std::max(at->amount, bytes);
                else if (out.clients.size() != AdapterClients::limit)
                    out.clients.insert(at, GpuClientAmount{record.pid, bytes});
                else
                    ++out.omitted;
            }
        }
        out.time = begin + (bootTime() - begin) / 2;
        out.available = successful != 0;
        out.complete = successful == 2 && !out.omitted;
    }
}

void GpuSampler::retainSources(const TrackingSources& sources) {
    for (std::size_t i = 0; i < devices_.size(); ++i)
        if (devices_[i].intel && !sources.gpuBusy[i])
            devices_[i].intel->stop();
}
void GpuSampler::read(HardwareReading& reading, const TrackingSources& sources, Temperatures* temperatures) {
    auto& vram = reading.vram;
    vram.fill({});
    auto& result = reading.gpu;
    result = {};
    reading.activity.fill(std::nullopt);
    retainSources(sources);
    std::array<char, 32> buf;
    for (std::size_t i = 0; i < devices_.size(); ++i) {
        auto& d = devices_[i];
        if (!sources.gpuBusy[i] && !sources.vram[i])
            continue;
        if (d.intel && sources.gpuBusy[i]) {
            if (faccessat(d.directory.fd, "class", F_OK, 0) == 0)
                reading.activity[i] = d.intel->read(asleep(d.directory.fd));
            else
                d.intel->stop();
        }
        const bool thermal = temperatures && sources.gpuBusy[i];
        if ((d.source == Device::Source::unavailable && !d.sysfsUsed && !d.sysfsTotal &&
             !(thermal && !d.temperatureInput.empty())) ||
            asleep(d.directory.fd))
            continue;
        auto bytes = [&](const char* name) {
            return proc::number<std::uint64_t>(attribute(d.directory.fd, name, buf)).value_or(VramReading::missing);
        };
        if (sources.vram[i] && d.sysfsUsed)
            vram[i].used = bytes("mem_info_vram_used");
        if (sources.vram[i] && d.sysfsTotal)
            vram[i].total = bytes("mem_info_vram_total");
        if (sources.gpuBusy[i] && d.source == Device::Source::sysfs) {
            const auto v = proc::number<unsigned>(attribute(d.directory.fd, "gpu_busy_percent", buf));
            if (v && *v <= 100)
                result.percent[i] = static_cast<std::uint8_t>(*v);
        } else if (d.source == Device::Source::nvml) {
            if (!d.handle &&
                (faccessat(d.directory.fd, "class", F_OK, 0) != 0 || nvidia_->byBus(d.bus.c_str(), &d.handle) != 0))
                continue;
            Nvidia::Utilization v{};
            if (sources.gpuBusy[i] && nvidia_->rates && nvidia_->rates(d.handle, &v) == 0 && v.gpu <= 100)
                result.percent[i] = static_cast<std::uint8_t>(v.gpu);
            Nvidia::Memory memory{};
            memory.version = sizeof(memory) | (2u << 24);
            if (sources.vram[i] && nvidia_->memory && nvidia_->memory(d.handle, &memory) == 0 &&
                memory.total != VramReading::missing) {
                vram[i].total = memory.total;
                if (memory.used <= memory.total)
                    vram[i].used = memory.used;
            }
        }
        if (thermal)
            temperatures->gpus[i] = readTemperature(d);
    }
}

float GpuSampler::readTemperature(Device& device) {
    if (device.source != Device::Source::nvml)
        return procglass::readTemperature(device.temperatureInput);
    constexpr unsigned gpuTemperatureField = 308; // NVML_FI_DEV_GPU_TEMP
    constexpr int doubleValue = 0;                // NVML_VALUE_TYPE_DOUBLE
    if (nvidia_->fields && !device.legacyTemperature) {
        Nvidia::Field field{};
        field.id = gpuTemperatureField;
        const auto call = nvidia_->fields(device.handle, 1, &field);
        const int status = call ? call : field.status;
        const auto value = std::bit_cast<double>(field.value);
        if (status == 0 && field.type == doubleValue && std::isfinite(value) && value >= -273.15 && value <= 250)
            return static_cast<float>(value);
        if (status == nvmlGpuLost) {
            device.handle = nullptr;
            return noReading;
        }
        // An older driver or adapter may reject the field while supporting the legacy call.
        device.legacyTemperature = status == nvmlNotSupported || status == nvmlInvalidArgument;
    }
    constexpr int gpuSensor = 0; // NVML_TEMPERATURE_GPU
    if (!nvidia_->temperature)
        return noReading;
    unsigned value{};
    const auto status = nvidia_->temperature(device.handle, gpuSensor, &value);
    if (status == nvmlGpuLost)
        device.handle = nullptr;
    return status == 0 && value <= 250 ? static_cast<float>(value) : noReading;
}
} // namespace procglass
