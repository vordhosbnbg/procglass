#include "collect/windows/GpuSampler.hpp"
#include "collect/NvmlTypes.hpp"
#include "collect/windows/NativeHandle.hpp"

#include <array>
#include <cstdio>

namespace procglass::windows {
namespace {
constexpr int nvmlSuccess = 0, nvmlNotSupported = 3;
struct DriverModule {
    // DCH drivers install NVML in System32. Use the OS directory even when launched from an extracted ZIP.
    HMODULE handle{LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)};
    DriverModule() = default;
    DriverModule(const DriverModule&) = delete;
    DriverModule& operator=(const DriverModule&) = delete;
    ~DriverModule() {
        if (handle)
            FreeLibrary(handle);
    }
    template <class T> T symbol(const char* name) const {
        return handle ? reinterpret_cast<T>(GetProcAddress(handle, name)) : nullptr;
    }
};
template <std::size_t Size> std::string_view text(const std::array<char, Size>& value) {
    const auto end = std::ranges::find(value, '\0');
    return end != value.end() ? std::string_view(value.data(), static_cast<std::size_t>(end - value.begin()))
                              : std::string_view{};
}
} // namespace

struct GpuSampler::State {
    struct Adapter {
        nvml::DeviceHandle* handle;
        bool gpuBusy, vram;
    };
    DriverModule module;
    int (*init)() = module.symbol<decltype(init)>("nvmlInit_v2");
    int (*shutdown)() = module.symbol<decltype(shutdown)>("nvmlShutdown");
    int (*count)(unsigned*) = module.symbol<decltype(count)>("nvmlDeviceGetCount_v2");
    int (*byIndex)(unsigned, nvml::DeviceHandle**) = module.symbol<decltype(byIndex)>("nvmlDeviceGetHandleByIndex_v2");
    int (*byBus)(const char*,
                 nvml::DeviceHandle**) = module.symbol<decltype(byBus)>("nvmlDeviceGetHandleByPciBusId_v2");
    int (*name)(nvml::DeviceHandle*, char*, unsigned) = module.symbol<decltype(name)>("nvmlDeviceGetName");
    int (*uuid)(nvml::DeviceHandle*, char*, unsigned) = module.symbol<decltype(uuid)>("nvmlDeviceGetUUID");
    int (*usage)(nvml::DeviceHandle*,
                 nvml::Utilization*) = module.symbol<decltype(usage)>("nvmlDeviceGetUtilizationRates");
    int (*memory)(nvml::DeviceHandle*, nvml::Memory*) = module.symbol<decltype(memory)>("nvmlDeviceGetMemoryInfo_v2");
    int (*temperature)(nvml::DeviceHandle*, unsigned,
                       unsigned*) = module.symbol<decltype(temperature)>("nvmlDeviceGetTemperature");
    bool ready = init && shutdown && count && byIndex && uuid && (usage || memory) && init() == nvmlSuccess;
    std::vector<Adapter> adapters;
    ~State() {
        if (ready)
            shutdown();
    }
    void discover(std::vector<GpuAdapter>& catalog) {
        unsigned found{};
        if (!ready || count(&found) != nvmlSuccess)
            return;
        const auto limit = std::min<std::size_t>(found, GpuPercentages::capacity);
        adapters.reserve(limit);
        catalog.reserve(limit);
        for (unsigned index = 0; index < limit; ++index) {
            nvml::DeviceHandle* handle{};
            if (byIndex(index, &handle) != nvmlSuccess || !handle)
                continue;
            std::array<char, 96> identifier{};
            if (uuid(handle, identifier.data(), static_cast<unsigned>(identifier.size())) != nvmlSuccess ||
                !text(identifier).starts_with("GPU-"))
                continue;
            const auto stableId = std::string("nvml:") + std::string(text(identifier));
            if (std::ranges::any_of(catalog, [&](const GpuAdapter& adapter) { return adapter.id == stableId; }))
                continue;
            std::array<char, 96> description{};
            if (name)
                name(handle, description.data(), static_cast<unsigned>(description.size()));
            std::string label = text(description).empty() ? "NVIDIA GPU" : std::string(text(description));
            const auto id = text(identifier);
            if (id.size() >= 8)
                label += " [" + std::string(id.substr(id.size() - 8)) + "]";
            nvml::Utilization gauge{};
            nvml::Memory ram;
            // A transient error leaves this source eligible. A declared lack of support avoids polling it.
            const bool busy = usage && usage(handle, &gauge) != nvmlNotSupported;
            const bool vram = memory && memory(handle, &ram) != nvmlNotSupported;
            if (busy || vram) {
                adapters.push_back({handle, busy, vram});
                catalog.push_back({std::move(label), busy, stableId});
            }
        }
    }
};

GpuSampler::GpuSampler(std::vector<GpuAdapter>& adapters) : state_(std::make_unique<State>()) {
    adapters.clear();
    state_->discover(adapters);
}
GpuSampler::~GpuSampler() = default;
std::optional<std::size_t> GpuSampler::pciAdapter(unsigned bus, unsigned device, unsigned function) const {
    if (!state_->ready || !state_->byBus || bus > 255 || device > 31 || function > 7)
        return {};
    std::array<char, 32> address{};
    std::snprintf(address.data(), address.size(), "0000:%02x:%02x.%x", bus, device, function);
    nvml::DeviceHandle* handle{};
    if (state_->byBus(address.data(), &handle) != nvmlSuccess || !handle)
        return {};
    const auto& adapters = state_->adapters;
    for (std::size_t i = 0; i < adapters.size(); ++i)
        if (handle == adapters[i].handle)
            return i;
    return {};
}
Temperatures GpuSampler::temperatures(const TrackingSources& sources) const {
    Temperatures readings;
    if (!state_->temperature)
        return readings;
    constexpr unsigned gpuSensor = 0;
    for (std::size_t i = 0; i < state_->adapters.size(); ++i) {
        unsigned celsius{};
        if (sources.gpuBusy[i] && state_->temperature(state_->adapters[i].handle, gpuSensor, &celsius) == nvmlSuccess &&
            celsius <= 120)
            readings.gpus[i] = static_cast<float>(celsius);
    }
    return readings;
}
void GpuSampler::read(const TrackingSources& sources, GpuPercentages& utilization, VramReadings& memory) const {
    utilization = {};
    memory.fill({});
    for (std::size_t i = 0; i < state_->adapters.size(); ++i) {
        const auto& adapter = state_->adapters[i];
        if (sources.gpuBusy[i] && adapter.gpuBusy) {
            nvml::Utilization value{};
            if (state_->usage(adapter.handle, &value) == nvmlSuccess && value.gpu <= 100)
                utilization.percent[i] = static_cast<std::uint8_t>(value.gpu);
        }
        if (sources.vram[i] && adapter.vram) {
            nvml::Memory value;
            if (state_->memory(adapter.handle, &value) == nvmlSuccess && value.total && value.used <= value.total &&
                value.total != VramReading::missing)
                memory[i] = {value.used, value.total};
        }
    }
}
} // namespace procglass::windows
