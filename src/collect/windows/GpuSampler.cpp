#include "collect/windows/GpuSampler.hpp"
#include "collect/NvmlTypes.hpp"
#include "collect/windows/BusySamples.hpp"
#include "collect/windows/NativeHandle.hpp"

#include <array>
#include <cstdio>

namespace procglass::windows {
namespace {
constexpr int nvmlSuccess = 0, nvmlNotSupported = 3;
constexpr int nvmlNotFound = 6;
std::uint64_t wallTime() {
    FILETIME time;
    GetSystemTimePreciseAsFileTime(&time);
    const auto ticks = (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
    return ticks / 10 - 11644473600000000ULL;
}
struct Sample {
    std::uint64_t timestamp;
    unsigned percent, padding;
};
static_assert(sizeof(Sample) == 16);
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
        detail::BusySamples batch{};
        bool polled{};
        std::optional<ClockReading> gaugeTime{};
        unsigned gaugeValue{};
        std::optional<GaugeInterval> held{};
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
    int (*samples)(nvml::DeviceHandle*, unsigned, std::uint64_t, unsigned*, unsigned*,
                   Sample*) = module.symbol<decltype(samples)>("nvmlDeviceGetSamples");
    std::array<Sample, detail::BusySamples::limit> scratch{};
    std::uint64_t generation{};
    int (*memory)(nvml::DeviceHandle*, nvml::Memory*) = module.symbol<decltype(memory)>("nvmlDeviceGetMemoryInfo_v2");
    int (*temperature)(nvml::DeviceHandle*, unsigned,
                       unsigned*) = module.symbol<decltype(temperature)>("nvmlDeviceGetTemperature");
    bool ready = init && shutdown && count && byIndex && uuid && (usage || memory) && init() == nvmlSuccess;
    std::vector<Adapter> adapters;
    void readBusy(Adapter& adapter, const CaptureClock& clock, Milliseconds period) {
        using namespace std::chrono_literals;
        const auto now = clock.now();
        if (!adapter.polled && samples) {
            adapter.batch.start(now, wallTime());
            unsigned type{}, size = static_cast<unsigned>(scratch.size());
            constexpr unsigned gpuUtilizationSamples = 1, unsignedValue = 1;
            const auto code =
                samples(adapter.handle, gpuUtilizationSamples, adapter.batch.cursor(), &type, &size, scratch.data());
            if (code == nvmlNotFound)
                return;
            if (code == nvmlSuccess && type == unsignedValue && size <= scratch.size()) {
                const auto utc = wallTime();
                const auto after = clock.now();
                for (const auto& sample : std::span(scratch).first(size))
                    adapter.batch.accept(sample.timestamp, sample.percent, utc);
                adapter.batch.finish(after, utc);
                return;
            }
            adapter.batch.reset();
            if (code != nvmlNotSupported)
                return;
            adapter.polled = true;
        }
        // No driver timestamps. Retain one sample-and-hold gauge at most
        // once a second, without a new timer or any fabricated subintervals.
        adapter.held.reset();
        if (adapter.gaugeTime && now.boot - adapter.gaugeTime->boot < 1s)
            return;
        nvml::Utilization value{};
        if (!usage || usage(adapter.handle, &value) != nvmlSuccess || value.gpu > 100) {
            adapter.gaugeTime.reset();
            return;
        }
        if (adapter.gaugeTime && remainedAwake(*adapter.gaugeTime, now) &&
            now.boot - adapter.gaugeTime->boot <= 2 * std::max(period, 1000ms)) {
            const float fraction = adapter.gaugeValue / 100.f;
            adapter.held = GaugeInterval{adapter.gaugeTime->boot, now.boot, fraction, fraction};
        }
        adapter.gaugeTime = now;
        adapter.gaugeValue = value.gpu;
    }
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
std::span<const GaugeInterval> GpuSampler::busy(std::size_t slot) const {
    if (slot >= state_->adapters.size())
        return {};
    const auto& adapter = state_->adapters[slot];
    if (adapter.held)
        return std::span(&*adapter.held, 1);
    // On 616.64 the initial NVML timestamps can run ahead of UTC until
    // the first clock correction around five seconds. Never backfill them.
    return adapter.batch.readings(Milliseconds{6000});
}
void GpuSampler::read(const TrackingSources& sources, const CaptureClock& clock, std::uint64_t generation,
                      VramReadings& memory, Milliseconds period) {
    memory.fill({});
    const bool changed = std::exchange(state_->generation, generation) != generation;
    for (std::size_t i = 0; i < state_->adapters.size(); ++i) {
        auto& adapter = state_->adapters[i];
        if (changed || !sources.gpuBusy[i]) {
            adapter.batch.reset();
            adapter.gaugeTime.reset();
            adapter.held.reset();
        }
        if (sources.gpuBusy[i] && adapter.gpuBusy)
            state_->readBusy(adapter, clock, period);
        if (sources.vram[i] && adapter.vram) {
            nvml::Memory value;
            if (state_->memory(adapter.handle, &value) == nvmlSuccess && value.total && value.used <= value.total &&
                value.total != VramReading::missing)
                memory[i] = {value.used, value.total};
        }
    }
}
} // namespace procglass::windows
