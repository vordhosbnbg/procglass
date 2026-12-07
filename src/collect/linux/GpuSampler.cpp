#include "collect/linux/GpuSampler.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <cmath>
#include <dlfcn.h>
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
struct GpuSampler::Nvidia {
    struct DeviceHandle;
    struct Utilization {
        unsigned gpu, memory;
    };
    struct Memory {
        unsigned version;
        unsigned long long total, reserved, free, used;
    };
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
    struct Scratch {
        std::array<Client, AdapterClients::limit> memory;
        std::array<ClientSample, 4096> utilization;
    };
    std::unique_ptr<Scratch> scratch;
    void* library = dlopen("libnvidia-ml.so.1", RTLD_LOCAL | RTLD_LAZY);
    template <class T> T symbol(const char* name) const {
        return library ? reinterpret_cast<T>(dlsym(library, name)) : nullptr;
    }
    int (*init)() = symbol<decltype(init)>("nvmlInit_v2");
    int (*shutdown)() = symbol<decltype(shutdown)>("nvmlShutdown");
    int (*byBus)(const char*, DeviceHandle**) = symbol<decltype(byBus)>("nvmlDeviceGetHandleByPciBusId_v2");
    int (*name)(DeviceHandle*, char*, unsigned) = symbol<decltype(name)>("nvmlDeviceGetName");
    int (*rates)(DeviceHandle*, Utilization*) = symbol<decltype(rates)>("nvmlDeviceGetUtilizationRates");
    int (*memory)(DeviceHandle*, Memory*) = symbol<decltype(memory)>("nvmlDeviceGetMemoryInfo_v2");
    using Clients = int (*)(DeviceHandle*, unsigned*, Client*);
    Clients graphics = symbol<Clients>("nvmlDeviceGetGraphicsRunningProcesses_v3");
    Clients compute = symbol<Clients>("nvmlDeviceGetComputeRunningProcesses_v3");
    int (*utilization)(DeviceHandle*, ClientSample*, unsigned*,
                       unsigned long long) = symbol<decltype(utilization)>("nvmlDeviceGetProcessUtilization");
    bool ready = init && shutdown && byBus && init() == 0;
    ~Nvidia() {
        if (ready)
            shutdown();
        if (library)
            dlclose(library);
    }
};
struct GpuSampler::Device {
    Directory directory;
    std::string bus;
    enum class Source { unavailable, sysfs, nvml } source;
    Nvidia::DeviceHandle* handle{};
    bool sysfsUsed, sysfsTotal;
    unsigned long long lastQuery{};
};

GpuSampler::GpuSampler(std::vector<GpuAdapter>& adapters, const fs::path& pciDevices) {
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
        devices_.push_back({std::move(dir), bus, source, handle, sysfsUsed, sysfsTotal});
        adapters.push_back({model + " · " + bus,
                            source == Device::Source::sysfs || (source == Device::Source::nvml && nvidia_->rates),
                            bus});
    }
}
GpuSampler::~GpuSampler() = default;

void GpuSampler::readClients(const TrackingSources& sources, GpuClientScan& output) {
    using namespace std::chrono;
    const auto now =
        static_cast<unsigned long long>(duration_cast<microseconds>(system_clock::now().time_since_epoch()).count());
    for (std::size_t i = 0; i < devices_.size(); ++i) {
        auto& d = devices_[i];
        auto& out = output[i];
        out.clients.clear();
        out.busyAvailable = out.memoryAvailable = false;
        const auto since = std::exchange(d.lastQuery, sources.gpuBusy[i] ? now : 0);
        if ((!sources.gpuBusy[i] && !sources.vram[i]) || d.source != Device::Source::nvml || asleep(d.directory.fd))
            continue;
        if (!d.handle && nvidia_->byBus(d.bus.c_str(), &d.handle) != 0)
            continue;
        if (!nvidia_->scratch)
            nvidia_->scratch = std::make_unique<Nvidia::Scratch>();
        auto& scratch = *nvidia_->scratch;
        // The two process lists overlap. Each reports the process's total device memory.
        auto client = [&](unsigned pid) -> GpuClientReading* {
            auto it = std::ranges::lower_bound(out.clients, pid, {}, &GpuClientReading::pid);
            if (it != out.clients.end() && it->pid == pid)
                return &*it;
            if (out.clients.size() >= AdapterClients::limit)
                return nullptr;
            return &*out.clients.insert(it, GpuClientReading{pid});
        };
        if (sources.vram[i])
            for (auto query : {nvidia_->graphics, nvidia_->compute}) {
                unsigned size = scratch.memory.size();
                if (!query || query(d.handle, &size, scratch.memory.data()) != 0 || size > scratch.memory.size())
                    continue;
                out.memoryAvailable = true;
                for (const auto& record : std::span(scratch.memory).first(size))
                    if (record.bytes != VramReading::missing)
                        if (auto* p = client(record.pid))
                            p->bytes = std::fmax(p->bytes, static_cast<double>(record.bytes));
            }
        if (!sources.gpuBusy[i] || !since || now < since || now - since > 8000000 || !nvidia_->utilization)
            continue;
        unsigned size = scratch.utilization.size();
        if (nvidia_->utilization(d.handle, scratch.utilization.data(), &size, since) != 0 ||
            size > scratch.utilization.size())
            continue;
        auto samples = std::span(scratch.utilization).first(size);
        std::ranges::sort(samples, {}, &Nvidia::ClientSample::timestamp);
        for (const auto& record : samples)
            if (record.timestamp > since && record.timestamp <= now && record.sm <= 100) {
                out.busyAvailable = true;
                if (auto* p = client(record.pid))
                    p->busy = record.sm / 100.;
            }
    }
}

GpuPercentages GpuSampler::read(VramReadings& vram, const TrackingSources& sources) {
    vram.fill({});
    GpuPercentages result;
    std::array<char, 32> buf;
    for (std::size_t i = 0; i < devices_.size(); ++i) {
        auto& d = devices_[i];
        if (!sources.gpuBusy[i] && !sources.vram[i])
            continue;
        if ((d.source == Device::Source::unavailable && !d.sysfsUsed && !d.sysfsTotal) || asleep(d.directory.fd))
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
    }
    return result;
}
} // namespace procglass
