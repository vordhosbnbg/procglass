// Standalone Windows SDK diagnostic. Only explicit live modes reserve device counters.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/NvidiaPm.hpp"
#include "collect/windows/WddmClients.hpp"
#include <cuda.h>
#include <cupti_activity.h>
#include <cupti_pmsampling.h>
#include <cupti_profiler_host.h>
#include <cupti_profiler_target.h>
#include <cupti_target.h>
#include <cupti_version.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <iterator>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <thread>
#include <utility>

namespace {
bool report(const char* operation, CUptiResult code) {
    const char* message{};
    cuptiGetResultString(code, &message);
    std::printf("%s=%d (%s)\n", operation, static_cast<int>(code), message ? message : "unknown");
    return code == CUPTI_SUCCESS;
}

long long ticks() {
    LARGE_INTEGER time;
    QueryPerformanceCounter(&time);
    return time.QuadPart;
}

bool anchor(const char* label, std::uint64_t& time) {
    const auto first = ticks();
    if (cuptiGetTimestamp(&time) != CUPTI_SUCCESS)
        return false;
    const auto last = ticks();
    std::printf("clock=%s qpc_begin=%lld cupti_ns=%llu qpc_end=%lld\n", label, first, time, last);
    std::fflush(stdout);
    return true;
}

using Names = std::array<const char*, 2>;
constexpr Names counters{"sm__thread_inst_executed_pred_on_realtime.sum", "dram__bytes.sum"};
// The optional history check resolves the same LUID as the Windows
// recorder. Raw sampling remains available on unqualified adapters.
struct HistoryCheck {
    procglass::windows::CaptureClock clock;
    std::optional<procglass::windows::detail::NvidiaPm> mapper;
    procglass::HardwareHistory history{3001}, reader{3001};
    std::size_t slot{}, mapped{};
    bool select(CUdevice device, std::string_view name, std::uint64_t luid, unsigned mask) {
        int sms{}, busWidth{}, memory{};
        if (name != "NVIDIA GeForce RTX 3080 Ti" || mask != 1 ||
            cuDeviceGetAttribute(&sms, CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT, device) != CUDA_SUCCESS ||
            cuDeviceGetAttribute(&busWidth, CU_DEVICE_ATTRIBUTE_GLOBAL_MEMORY_BUS_WIDTH, device) != CUDA_SUCCESS ||
            cuDeviceGetAttribute(&memory, CU_DEVICE_ATTRIBUTE_MEMORY_CLOCK_RATE, device) != CUDA_SUCCESS || sms != 80 ||
            busWidth != 384 || memory != 9'501'000)
            return false;
        std::vector<procglass::GpuAdapter> catalog;
        procglass::windows::GpuSampler gpu(catalog);
        procglass::windows::WddmClients clients(gpu);
        const auto& ids = clients.adapters();
        const auto where = std::ranges::find(ids, luid);
        if (where == ids.end() || std::ranges::count(ids, luid) != 1)
            return false;
        slot = static_cast<std::size_t>(where - ids.begin());
        std::printf("history_slot=%zu instructions_s=%.0f bytes_s=%.0f\n", slot,
                    procglass::windows::detail::NvidiaPm::instructionsPerSecond,
                    procglass::windows::detail::NvidiaPm::bytesPerSecond);
        return true;
    }
    void start(std::uint64_t ns) {
        const auto anchor = clock.now();
        mapper.emplace(anchor, ns);
        std::printf("origin_ms=%lld anchor_ns=%llu\n", anchor.boot.count(), ns);
    }
    bool observe(std::uint64_t ns, procglass::windows::detail::PmReading reading) {
        using namespace procglass;
        using namespace std::chrono_literals;
        const auto now = clock.now();
        const auto mappedRow = mapper->accept(now, ns, reading);
        if (!mappedRow)
            return false;
        const auto& row = *mappedRow;
        history.observeGpuCounters(slot, std::span(&row, 1));
        history.discardBefore(now.boot - 5min);
        history.publishTrayTo(reader);
        if (reader.valueAt(Metric::gpuExecution, row.begin, slot) != row.execution ||
            reader.valueAt(Metric::gpuBandwidth, row.begin, slot) != row.bandwidth)
            return false;
        std::printf("mapped=%zu start_ms=%lld end_ms=%lld clock_ms=%lld execution=%.17g bandwidth=%.17g\n", ++mapped,
                    row.begin.count(), row.end.count(), now.boot.count(), row.execution, row.bandwidth);
        return true;
    }
};

struct Sampling {
    bool enabled{};
    int streamSeconds{};
    HistoryCheck* history{};
};

std::uint64_t cpuTime() {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return 0;
    const auto units = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return units(kernel) + units(user);
}

struct Decoder {
    CUpti_Profiler_Host_Object* host;
    Names names;
    CUpti_PmSampling_CounterDataImage_Initialize_Params& image;
    std::size_t capacity;
    std::uint64_t started;
    HistoryCheck* history;
    std::size_t cursor{}, total{}, resets{};
    std::uint64_t previous{};

    bool drain(std::uint64_t stopped) {
        CUpti_PmSampling_DecodeData_Params decode{};
        decode.structSize = CUpti_PmSampling_DecodeData_Params_STRUCT_SIZE;
        decode.pPmSamplingObject = image.pPmSamplingObject;
        decode.pCounterDataImage = image.pCounterData;
        decode.counterDataImageSize = image.counterDataSize;
        const auto status = cuptiPmSamplingDecodeData(&decode);
        if (status != CUPTI_SUCCESS || decode.overflow ||
            decode.decodeStopReason != CUPTI_PM_SAMPLING_DECODE_STOP_REASON_END_OF_RECORDS) {
            report("decode", status);
            std::printf("overflow=%u reason=%d\n", unsigned(decode.overflow), int(decode.decodeStopReason));
            return false;
        }
        CUpti_PmSampling_GetCounterDataInfo_Params info{};
        info.structSize = CUpti_PmSampling_GetCounterDataInfo_Params_STRUCT_SIZE;
        info.pCounterDataImage = image.pCounterData;
        info.counterDataImageSize = image.counterDataSize;
        const auto counted = cuptiPmSamplingGetCounterDataInfo(&info);
        if (counted != CUPTI_SUCCESS)
            return report("counter_info", counted);
        if (info.numCompletedSamples < cursor || info.numCompletedSamples > info.numPopulatedSamples ||
            info.numPopulatedSamples > capacity || (stopped && info.numCompletedSamples != info.numPopulatedSamples))
            return false;
        for (; cursor < info.numCompletedSamples; ++cursor, ++total) {
            if (!emit(stopped))
                return false;
        }
        // Leave headroom for a delayed poll. Never erase an incomplete record.
        if (!stopped && cursor >= capacity * 3 / 4 && cursor == info.numPopulatedSamples) {
            const auto reset = cuptiPmSamplingCounterDataImageInitialize(&image);
            if (reset != CUPTI_SUCCESS)
                return report("counter_reset", reset);
            ++resets;
            cursor = 0;
            std::printf("reset=%zu completed=%zu\n", resets, total);
        }
        std::fflush(stdout);
        return true;
    }

    bool emit(std::uint64_t stopped) {
        CUpti_PmSampling_CounterData_GetSampleInfo_Params sample{};
        sample.structSize = CUpti_PmSampling_CounterData_GetSampleInfo_Params_STRUCT_SIZE;
        sample.pPmSamplingObject = image.pPmSamplingObject;
        sample.pCounterDataImage = image.pCounterData;
        sample.counterDataImageSize = image.counterDataSize;
        sample.sampleIndex = cursor;
        const auto status = cuptiPmSamplingCounterDataGetSampleInfo(&sample);
        if (status != CUPTI_SUCCESS)
            return report("sample_info", status);
        const auto start = sample.startTimestamp;
        const auto end = sample.endTimestamp;
        if (total == 0) {
            // CUPTI's first record can have an uninitialized start time.
            std::printf("baseline_begin_ns=%llu baseline_end_ns=%llu\n", start, end);
            previous = end;
            std::uint64_t now{};
            return cuptiGetTimestamp(&now) == CUPTI_SUCCESS && end > started && end - started <= 101'000'000 &&
                   end <= now && (!stopped || end <= stopped);
        }
        // CUPTI can revise its time conversion between drains. Retain both
        // raw endpoints for replay, including small gaps and overlaps.
        const auto skew = std::max(start, previous) - std::min(start, previous);
        if (skew > 10'000 || end <= start || (stopped && end > stopped) || end - start < 99'000'000 ||
            end - start > 101'000'000) {
            std::printf("invalid_time=%zu begin_ns=%llu end_ns=%llu\n", total, start, end);
            return false;
        }
        double values[2]{};
        CUpti_Profiler_Host_EvaluateToGpuValues_Params read{};
        read.structSize = CUpti_Profiler_Host_EvaluateToGpuValues_Params_STRUCT_SIZE;
        read.pHostObject = host;
        read.pCounterDataImage = image.pCounterData;
        read.counterDataImageSize = image.counterDataSize;
        read.rangeIndex = cursor;
        read.ppMetricNames = names.data();
        read.numMetrics = names.size();
        read.pMetricValues = values;
        const auto evaluated = cuptiProfilerHostEvaluateToGpuValues(&read);
        if (evaluated != CUPTI_SUCCESS)
            return report("evaluate", evaluated);
        for (auto value : values)
            if (!std::isfinite(value) || value < 0)
                return false;
        std::uint64_t now{};
        const auto first = ticks();
        if (cuptiGetTimestamp(&now) != CUPTI_SUCCESS || now < end)
            return false;
        const auto last = ticks();
        std::printf("sample=%zu begin_ns=%llu end_ns=%llu instructions=%.17g bytes=%.17g "
                    "qpc_first=%lld delivered_ns=%llu qpc_last=%lld\n",
                    total, start, end, values[0], values[1], first, now, last);
        previous = end;
        return !history || history->observe(now, {start, end, values[0], values[1]});
    }
};

bool collect(CUpti_Profiler_Host_Object* host, CUpti_PmSampling_Object* session, Names names,
             const CUpti_Profiler_Host_GetConfigImage_Params& image, Sampling live) {
    CUpti_PmSampling_SetConfig_Params config{};
    config.structSize = CUpti_PmSampling_SetConfig_Params_STRUCT_SIZE;
    config.pPmSamplingObject = session;
    config.configSize = image.configImageSize;
    config.pConfig = image.pConfigImage;
    config.hardwareBufferSize = 4 * 1024 * 1024;
    config.samplingInterval = 100'000'000;
    config.triggerMode = CUPTI_PM_SAMPLING_TRIGGER_MODE_GPU_TIME_INTERVAL;
    config.hwBufferAppendMode = CUPTI_PM_SAMPLING_HARDWARE_BUFFER_APPEND_MODE_KEEP_OLDEST;
    if (!report("configure", cuptiPmSamplingSetConfig(&config)))
        return false;

    CUpti_PmSampling_GetCounterDataSize_Params size{};
    size.structSize = CUpti_PmSampling_GetCounterDataSize_Params_STRUCT_SIZE;
    size.pPmSamplingObject = session;
    size.pMetricNames = names.data();
    size.numMetrics = names.size();
    size.maxSamples = 128;
    if (!report("counter_size", cuptiPmSamplingGetCounterDataSize(&size)) || !size.counterDataSize ||
        size.counterDataSize > 32 * 1024 * 1024)
        return false;
    const std::unique_ptr<std::uint8_t[]> buffer{new (std::nothrow) std::uint8_t[size.counterDataSize]};
    if (!buffer)
        return false;
    CUpti_PmSampling_CounterDataImage_Initialize_Params init{};
    init.structSize = CUpti_PmSampling_CounterDataImage_Initialize_Params_STRUCT_SIZE;
    init.pPmSamplingObject = session;
    init.counterDataSize = size.counterDataSize;
    init.pCounterData = buffer.get();
    std::uint64_t before{}, started{}, stopped{};
    if (!report("counter_init", cuptiPmSamplingCounterDataImageInitialize(&init)) || !anchor("before", before))
        return false;
    CUpti_PmSampling_Start_Params start{};
    start.structSize = CUpti_PmSampling_Start_Params_STRUCT_SIZE;
    start.pPmSamplingObject = session;
    if (!report("start", cuptiPmSamplingStart(&start)))
        return false;
    const auto cpu = cpuTime();
    bool ok = anchor("started", started) && started >= before;
    Decoder decoder{host, names, init, size.maxSamples, started, live.history};
    if (ok && live.history)
        live.history->start(started);
    const auto streamSeconds = live.streamSeconds;
    const auto seconds = streamSeconds ? streamSeconds : 6;
    if (streamSeconds) {
        std::printf("stream_seconds=%d counter_bytes=%zu capacity=%u\n", seconds, size.counterDataSize,
                    size.maxSamples);
        using namespace std::chrono;
        // Poll behind the GPU trigger. One drain covers any skipped polls.
        const auto origin = steady_clock::now() + 15ms;
        const auto end = origin + std::chrono::seconds(seconds);
        auto next = origin + 100ms;
        while (ok && next < end) {
            std::this_thread::sleep_until(next);
            ok = decoder.drain(0);
            next += (1 + (steady_clock::now() - next) / 100ms) * 100ms;
        }
        if (ok)
            std::this_thread::sleep_until(end);
    } else if (ok) {
        Sleep(6000);
    }
    CUpti_PmSampling_Stop_Params stop{};
    stop.structSize = CUpti_PmSampling_Stop_Params_STRUCT_SIZE;
    stop.pPmSamplingObject = session;
    if (!report("stop", cuptiPmSamplingStop(&stop)) || !ok || !anchor("stopped", stopped) || stopped <= started ||
        !decoder.drain(stopped))
        return false;
    const auto finalCpu = cpuTime();
    std::printf("decode=0\noverflow=0\npopulated=%zu completed=%zu resets=%zu cpu_100ns=%llu\n", decoder.total,
                decoder.total, decoder.resets, finalCpu >= cpu ? finalCpu - cpu : 0);
    return decoder.total == static_cast<std::size_t>(seconds) * 10 && decoder.previous <= stopped &&
           stopped - decoder.previous <= 101'000'000;
}

bool sampleDevice(std::size_t ordinal, CUpti_Profiler_Host_Object* host, Names names,
                  const CUpti_Profiler_Host_GetConfigImage_Params& image, Sampling live) {
    CUpti_PmSampling_Enable_Params enable{};
    enable.structSize = CUpti_PmSampling_Enable_Params_STRUCT_SIZE;
    enable.deviceIndex = ordinal;
    if (!report("enable", cuptiPmSamplingEnable(&enable)))
        return false;
    const auto ok = collect(host, enable.pPmSamplingObject, names, image, live);
    CUpti_PmSampling_Disable_Params disable{};
    disable.structSize = CUpti_PmSampling_Disable_Params_STRUCT_SIZE;
    disable.pPmSamplingObject = enable.pPmSamplingObject;
    return report("disable", cuptiPmSamplingDisable(&disable)) && ok;
}

// Compare host schedules in memory. An equal schedule leaves the direct
// driver program and its topology requirements unverified.
struct Schedule {
    std::unique_ptr<std::uint8_t[]> bytes;
    std::size_t size{};
    bool operator==(const Schedule& other) const {
        return size == other.size && (!size || std::equal(bytes.get(), bytes.get() + size, other.bytes.get()));
    }
};
enum class ConfigError { unsupported, failure };
using ConfigResult = std::expected<Schedule, ConfigError>;

ConfigResult buildConfig(CUpti_Profiler_Host_Object* host, std::size_t ordinal, Sampling live, Names names) {
    if (live.enabled && names != counters)
        return std::unexpected(ConfigError::failure);
    const std::span requested{names.data(), names[1] ? names.size() : 1};
    bool deviceWide = true;
    for (const auto* name : requested) {
        CUpti_Profiler_Host_GetMetricProperties_Params property{};
        property.structSize = CUpti_Profiler_Host_GetMetricProperties_Params_STRUCT_SIZE;
        property.pHostObject = host;
        property.pMetricName = name;
        property.metricCollectionScope = CUPTI_METRIC_COLLECTION_SCOPE_INVALID;
        const auto status = cuptiProfilerHostGetMetricProperties(&property);
        if (status == CUPTI_ERROR_INVALID_METRIC_NAME) {
            std::printf("missing_metric=%s\n", name);
            return std::unexpected(ConfigError::unsupported);
        }
        if (!report("properties", status))
            return std::unexpected(ConfigError::failure);
        const auto scope = property.metricCollectionScope;
        std::printf("metric=%s scope=%s\n", name,
                    scope == CUPTI_METRIC_COLLECTION_SCOPE_DEVICE    ? "device"
                    : scope == CUPTI_METRIC_COLLECTION_SCOPE_CONTEXT ? "context"
                                                                     : "unknown");
        deviceWide &= scope == CUPTI_METRIC_COLLECTION_SCOPE_DEVICE;
    }
    CUpti_Profiler_Host_ConfigAddMetrics_Params metrics{};
    metrics.structSize = CUpti_Profiler_Host_ConfigAddMetrics_Params_STRUCT_SIZE;
    metrics.pHostObject = host;
    metrics.ppMetricNames = requested.data();
    metrics.numMetrics = requested.size();
    if (!report("add_metrics", cuptiProfilerHostConfigAddMetrics(&metrics)))
        return std::unexpected(ConfigError::failure);
    CUpti_Profiler_Host_GetConfigImageSize_Params size{};
    size.structSize = CUpti_Profiler_Host_GetConfigImageSize_Params_STRUCT_SIZE;
    size.pHostObject = host;
    if (!report("config_size", cuptiProfilerHostGetConfigImageSize(&size)) || !size.configImageSize ||
        size.configImageSize > 16 * 1024 * 1024)
        return std::unexpected(ConfigError::failure);
    std::unique_ptr<std::uint8_t[]> buffer{new (std::nothrow) std::uint8_t[size.configImageSize]};
    if (!buffer)
        return std::unexpected(ConfigError::failure);
    CUpti_Profiler_Host_GetConfigImage_Params image{};
    image.structSize = CUpti_Profiler_Host_GetConfigImage_Params_STRUCT_SIZE;
    image.pHostObject = host;
    image.configImageSize = size.configImageSize;
    image.pConfigImage = buffer.get();
    if (!report("config_read", cuptiProfilerHostGetConfigImage(&image)))
        return std::unexpected(ConfigError::failure);
    CUpti_Profiler_Host_GetNumOfPasses_Params passes{};
    passes.structSize = CUpti_Profiler_Host_GetNumOfPasses_Params_STRUCT_SIZE;
    passes.configImageSize = size.configImageSize;
    passes.pConfigImage = buffer.get();
    if (!report("passes", cuptiProfilerHostGetNumOfPasses(&passes)))
        return std::unexpected(ConfigError::failure);
    std::printf("config_bytes=%zu passes=%zu device_scope=%d\n", size.configImageSize, passes.numOfPasses, deviceWide);
    if (!deviceWide || passes.numOfPasses != 1)
        return std::unexpected(ConfigError::unsupported);
    if (live.enabled && !sampleDevice(ordinal, host, names, image, live))
        return std::unexpected(ConfigError::failure);
    return Schedule{std::move(buffer), size.configImageSize};
}

ConfigResult configure(const char* chip, const std::uint8_t* availability, std::size_t ordinal, Sampling live,
                       Names names = counters) {
    CUpti_Profiler_Host_Initialize_Params init{};
    init.structSize = CUpti_Profiler_Host_Initialize_Params_STRUCT_SIZE;
    init.profilerType = CUPTI_PROFILER_TYPE_PM_SAMPLING;
    init.pChipName = chip;
    init.pCounterAvailabilityImage = availability;
    if (!report("host_initialize", cuptiProfilerHostInitialize(&init)))
        return std::unexpected(ConfigError::failure);
    auto result = buildConfig(init.pHostObject, ordinal, live, names);
    CUpti_Profiler_Host_Deinitialize_Params done{};
    done.structSize = CUpti_Profiler_Host_Deinitialize_Params_STRUCT_SIZE;
    done.pHostObject = init.pHostObject;
    if (!report("host_deinitialize", cuptiProfilerHostDeinitialize(&done)))
        return std::unexpected(ConfigError::failure);
    return result;
}

// Send only host-generated images to the offline comparison tool through
// its pipe. No adapter identity, availability data or driver program.
bool sendImages(const char* chip, const Schedule& pair) {
    const auto send = [chip](const char* variant, const Schedule& image) {
        constexpr std::size_t limit = 4096;
        if (image.size > limit)
            return false;
        constexpr char hex[] = "0123456789abcdef";
        std::array<char, limit * 2 + 1> encoded{};
        for (std::size_t i = 0; i < image.size; ++i) {
            encoded[2 * i] = hex[image.bytes[i] >> 4];
            encoded[2 * i + 1] = hex[image.bytes[i] & 15];
        }
        return std::printf("image %s %s %s\n", chip, variant, encoded.data()) > 0;
    };
    const auto control = [&](const char* variant, Names names) {
        const auto image = configure(chip, nullptr, 0, {}, names);
        return image && send(variant, *image);
    };
    if (!send("pair", pair) || !control("reverse", {counters[1], counters[0]}) || !control("sm", {counters[0]}) ||
        !control("dram", {counters[1]}))
        return false;
    return std::string_view(chip) != "GA102" ||
           (control("read", {"dram__bytes_read.sum"}) && control("write", {"dram__bytes_write.sum"}));
}

// Offline inventory only. A single-pass schedule establishes neither
// hardware support for the timer nor compatibility with direct sampling.
bool catalog(bool images) {
    if (images && GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE)
        return false;
    CUpti_Profiler_Host_GetSupportedChips_Params list{};
    list.structSize = CUpti_Profiler_Host_GetSupportedChips_Params_STRUCT_SIZE;
    std::array<Schedule, 128> seen{};
    if (!report("list", cuptiProfilerHostGetSupportedChips(&list)) || !list.ppChipNames || !list.numChips ||
        list.numChips > seen.size())
        return false;
    std::size_t accepted{}, distinct{}, remaining = 16 * 1024 * 1024;
    for (std::size_t i = 0; i < list.numChips; ++i) {
        const auto* name = list.ppChipNames[i];
        if (!name)
            return false;
        std::printf("testing=%s\n", name);
        auto first = configure(name, nullptr, 0, {});
        if (!first) {
            if (first.error() != ConfigError::unsupported)
                return false;
            std::printf("offline=%s single_pass=0\n", name);
            continue;
        }
        const auto second = configure(name, nullptr, 0, {});
        if (!second || *first != *second)
            return false;
        if (images && !sendImages(name, *first))
            return false;
        ++accepted;
        const auto match = std::find(seen.begin(), seen.begin() + i, *first);
        const auto index = static_cast<std::size_t>(match - seen.begin());
        std::printf("offline=%s bytes=%zu repeat=1 first_match=%s\n", name, first->size, list.ppChipNames[index]);
        if (index == i) {
            if (first->size > remaining)
                return false;
            ++distinct;
            remaining -= first->size;
            seen[i] = std::move(*first);
        }
    }
    std::printf("chips=%zu single_pass=%zu distinct=%zu\n", list.numChips, accepted, distinct);
    return true;
}

enum class Check { availability, metrics, compare };

bool checkMetrics(std::size_t ordinal, const std::uint8_t* availability, Sampling live, Check check) {
    CUpti_Device_GetChipName_Params chip{};
    chip.structSize = CUpti_Device_GetChipName_Params_STRUCT_SIZE;
    chip.deviceIndex = ordinal;
    if (!report("chip_name", cuptiDeviceGetChipName(&chip)) || !chip.pChipName)
        return false;
    std::printf("chip=%s\n", chip.pChipName);
    const auto actual = configure(chip.pChipName, availability, ordinal, live);
    if (!actual || check != Check::compare)
        return actual.has_value();
    const auto offline = configure(chip.pChipName, nullptr, ordinal, {});
    if (!offline)
        return false;
    const bool same = *actual == *offline;
    std::printf("chip=%s device_bytes=%zu offline_bytes=%zu identical=%d\n", chip.pChipName, actual->size,
                offline->size, same);
    return same;
}

bool query(CUdevice device, std::size_t ordinal, Check check, Sampling live) {
    CUpti_Profiler_DeviceSupported_Params support{};
    support.structSize = CUpti_Profiler_DeviceSupported_Params_STRUCT_SIZE;
    support.cuDevice = device;
    support.api = CUPTI_PROFILER_PM_SAMPLING;
    if (!report("support", cuptiProfilerDeviceSupported(&support)))
        return false;
    std::printf("pm_supported=%d architecture=%d sku=%d\n", static_cast<int>(support.isSupported),
                static_cast<int>(support.architecture), static_cast<int>(support.sku));
    if (support.isSupported != CUPTI_PROFILER_CONFIGURATION_SUPPORTED)
        return false;

    CUpti_PmSampling_GetCounterAvailability_Params request{};
    request.structSize = CUpti_PmSampling_GetCounterAvailability_Params_STRUCT_SIZE;
    request.deviceIndex = ordinal;
    if (!report("availability_size", cuptiPmSamplingGetCounterAvailability(&request)))
        return false;
    const auto size = request.counterAvailabilityImageSize;
    std::printf("availability_bytes=%zu\n", size);
    if (!size || size > 16 * 1024 * 1024)
        return false;
    const std::unique_ptr<std::uint8_t[]> image{new (std::nothrow) std::uint8_t[size]};
    if (!image)
        return false;
    request.pCounterAvailabilityImage = image.get();
    return report("availability_read", cuptiPmSamplingGetCounterAvailability(&request)) &&
           request.counterAvailabilityImageSize == size &&
           (check == Check::availability || checkMetrics(ordinal, image.get(), live, check));
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--catalog")
        return catalog(false) ? 0 : 1;
    if (argc == 2 && std::string_view(argv[1]) == "--catalog-images")
        return catalog(true) ? 0 : 1;
    const bool compare = argc == 2 && std::string_view(argv[1]) == "--compare-config";
    const bool metrics = argc == 2 && std::string_view(argv[1]) == "--metrics";
    const bool history = argc == 4 && std::string_view(argv[1]) == "--history";
    const bool streaming = history || (argc == 4 && std::string_view(argv[1]) == "--stream");
    const bool live = streaming || (argc == 3 && std::string_view(argv[1]) == "--sample");
    Sampling sampling{live};
    std::optional<HistoryCheck> check;
    if (history)
        sampling.history = &check.emplace();
    if (streaming) {
        const std::string_view duration(argv[3]);
        const auto end = duration.data() + duration.size();
        const auto result = std::from_chars(duration.data(), end, sampling.streamSeconds);
        if (result.ec != std::errc{} || result.ptr != end || sampling.streamSeconds < 6 || sampling.streamSeconds > 320)
            return 2;
    }
    if (argc != 1 && !metrics && !compare && !live)
        return 2;
    const auto mode = compare ? Check::compare : (metrics || live ? Check::metrics : Check::availability);
    int selected{};
    if (live) {
        const std::string_view arg(argv[2]);
        const auto end = arg.data() + arg.size();
        const auto parsed = std::from_chars(arg.data(), end, selected);
        if (parsed.ec != std::errc{} || parsed.ptr != end || selected < 0)
            return 2;
    }
    int count{};
    unsigned version{};
    if (cuInit(0) != CUDA_SUCCESS || cuDeviceGetCount(&count) != CUDA_SUCCESS || count <= selected ||
        !report("cupti_version", cuptiGetVersion(&version)))
        return 2;
    std::printf("devices=%d version=%u\n", count, version);
    CUpti_Profiler_Initialize_Params init{};
    init.structSize = CUpti_Profiler_Initialize_Params_STRUCT_SIZE;
    if (!report("initialize", cuptiProfilerInitialize(&init)))
        return 2;
    bool available = true;
    for (int i = 0; i < count; ++i) {
        if (live && i != selected)
            continue;
        CUdevice device{};
        char name[256]{}, bus[32]{};
        if (cuDeviceGet(&device, i) != CUDA_SUCCESS || cuDeviceGetName(name, sizeof(name), device) != CUDA_SUCCESS ||
            cuDeviceGetPCIBusId(bus, sizeof(bus), device) != CUDA_SUCCESS) {
            available = false;
            continue;
        }
        std::printf("device=%d name=%s pci=%s\n", i, name, bus);
        if (live) {
            std::uint64_t luid{};
            unsigned mask{};
            LARGE_INTEGER hz{};
            if (cuDeviceGetLuid(reinterpret_cast<char*>(&luid), &mask, device) != CUDA_SUCCESS || !luid || !mask ||
                (mask & (mask - 1)) || !QueryPerformanceFrequency(&hz)) {
                available = false;
                break;
            }
            if (check && !check->select(device, name, luid, mask)) {
                available = false;
                break;
            }
            std::printf("luid=%llu node_mask=%u qpc_hz=%lld\n", luid, mask, hz.QuadPart);
        }
        available &= query(device, static_cast<std::size_t>(i), mode, sampling);
    }
    CUpti_Profiler_DeInitialize_Params done{};
    done.structSize = CUpti_Profiler_DeInitialize_Params_STRUCT_SIZE;
    if (!report("deinitialize", cuptiProfilerDeInitialize(&done)))
        return 2;
    return available ? 0 : 1;
}
