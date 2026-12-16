// Standalone Windows SDK diagnostic. Only --sample reserves device counters.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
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
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <memory>
#include <new>
#include <string_view>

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
bool collect(CUpti_Profiler_Host_Object* host, CUpti_PmSampling_Object* session, Names names,
             const CUpti_Profiler_Host_GetConfigImage_Params& image) {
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
    const bool anchored = anchor("started", started);
    Sleep(6000);
    CUpti_PmSampling_Stop_Params stop{};
    stop.structSize = CUpti_PmSampling_Stop_Params_STRUCT_SIZE;
    stop.pPmSamplingObject = session;
    if (!report("stop", cuptiPmSamplingStop(&stop)) || !anchored || !anchor("stopped", stopped) || started < before ||
        stopped <= started)
        return false;

    CUpti_PmSampling_DecodeData_Params decode{};
    decode.structSize = CUpti_PmSampling_DecodeData_Params_STRUCT_SIZE;
    decode.pPmSamplingObject = session;
    decode.pCounterDataImage = buffer.get();
    decode.counterDataImageSize = size.counterDataSize;
    if (!report("decode", cuptiPmSamplingDecodeData(&decode)))
        return false;
    std::printf("overflow=%u reason=%d\n", unsigned(decode.overflow), int(decode.decodeStopReason));
    if (decode.overflow || decode.decodeStopReason != CUPTI_PM_SAMPLING_DECODE_STOP_REASON_END_OF_RECORDS)
        return false;
    CUpti_PmSampling_GetCounterDataInfo_Params info{};
    info.structSize = CUpti_PmSampling_GetCounterDataInfo_Params_STRUCT_SIZE;
    info.pCounterDataImage = buffer.get();
    info.counterDataImageSize = size.counterDataSize;
    if (!report("counter_info", cuptiPmSamplingGetCounterDataInfo(&info)))
        return false;
    std::printf("populated=%zu completed=%zu\n", info.numPopulatedSamples, info.numCompletedSamples);
    if (info.numCompletedSamples < 2 || info.numCompletedSamples > size.maxSamples ||
        info.numCompletedSamples > info.numPopulatedSamples)
        return false;
    std::uint64_t previous{};
    bool valid = true;
    for (std::size_t i = 0; i < info.numCompletedSamples; ++i) {
        CUpti_PmSampling_CounterData_GetSampleInfo_Params sample{};
        sample.structSize = CUpti_PmSampling_CounterData_GetSampleInfo_Params_STRUCT_SIZE;
        sample.pPmSamplingObject = session;
        sample.pCounterDataImage = buffer.get();
        sample.counterDataImageSize = size.counterDataSize;
        sample.sampleIndex = i;
        const auto status = cuptiPmSamplingCounterDataGetSampleInfo(&sample);
        if (status != CUPTI_SUCCESS)
            return report("sample_info", status);
        // The first completed record can have an uninitialized start time.
        // Its end is only a baseline, never a measured interval.
        if (i == 0) {
            std::printf("baseline_begin_ns=%llu baseline_end_ns=%llu\n", sample.startTimestamp, sample.endTimestamp);
            if (sample.endTimestamp <= started || sample.endTimestamp > stopped)
                return false;
            previous = sample.endTimestamp;
            continue;
        }
        if (sample.startTimestamp != previous || sample.startTimestamp >= sample.endTimestamp ||
            sample.endTimestamp > stopped) {
            std::printf("invalid_time=%zu begin_ns=%llu end_ns=%llu\n", i, sample.startTimestamp, sample.endTimestamp);
            valid = false;
        }
        previous = std::max(previous, sample.endTimestamp);
        double values[2]{};
        CUpti_Profiler_Host_EvaluateToGpuValues_Params read{};
        read.structSize = CUpti_Profiler_Host_EvaluateToGpuValues_Params_STRUCT_SIZE;
        read.pHostObject = host;
        read.pCounterDataImage = buffer.get();
        read.counterDataImageSize = size.counterDataSize;
        read.rangeIndex = i;
        read.ppMetricNames = names.data();
        read.numMetrics = names.size();
        read.pMetricValues = values;
        const auto evaluated = cuptiProfilerHostEvaluateToGpuValues(&read);
        if (evaluated != CUPTI_SUCCESS)
            return report("evaluate", evaluated);
        for (auto value : values)
            if (!std::isfinite(value) || value < 0)
                valid = false;
        std::printf("sample=%zu begin_ns=%llu end_ns=%llu instructions=%.17g bytes=%.17g\n", i, sample.startTimestamp,
                    sample.endTimestamp, values[0], values[1]);
    }
    return valid;
}

bool sampleDevice(std::size_t ordinal, CUpti_Profiler_Host_Object* host, Names names,
                  const CUpti_Profiler_Host_GetConfigImage_Params& image) {
    CUpti_PmSampling_Enable_Params enable{};
    enable.structSize = CUpti_PmSampling_Enable_Params_STRUCT_SIZE;
    enable.deviceIndex = ordinal;
    if (!report("enable", cuptiPmSamplingEnable(&enable)))
        return false;
    const auto ok = collect(host, enable.pPmSamplingObject, names, image);
    CUpti_PmSampling_Disable_Params disable{};
    disable.structSize = CUpti_PmSampling_Disable_Params_STRUCT_SIZE;
    disable.pPmSamplingObject = enable.pPmSamplingObject;
    return report("disable", cuptiPmSamplingDisable(&disable)) && ok;
}

bool buildConfig(CUpti_Profiler_Host_Object* host, std::size_t ordinal, bool live) {
    Names names{"sm__thread_inst_executed_pred_on_realtime.sum", "dram__bytes.sum"};
    bool deviceWide = true;
    for (const auto* name : names) {
        CUpti_Profiler_Host_GetMetricProperties_Params property{};
        property.structSize = CUpti_Profiler_Host_GetMetricProperties_Params_STRUCT_SIZE;
        property.pHostObject = host;
        property.pMetricName = name;
        property.metricCollectionScope = CUPTI_METRIC_COLLECTION_SCOPE_INVALID;
        if (!report("properties", cuptiProfilerHostGetMetricProperties(&property)))
            return false;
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
    metrics.ppMetricNames = names.data();
    metrics.numMetrics = std::size(names);
    if (!report("add_metrics", cuptiProfilerHostConfigAddMetrics(&metrics)))
        return false;
    CUpti_Profiler_Host_GetConfigImageSize_Params size{};
    size.structSize = CUpti_Profiler_Host_GetConfigImageSize_Params_STRUCT_SIZE;
    size.pHostObject = host;
    if (!report("config_size", cuptiProfilerHostGetConfigImageSize(&size)) || !size.configImageSize ||
        size.configImageSize > 16 * 1024 * 1024)
        return false;
    const std::unique_ptr<std::uint8_t[]> buffer{new (std::nothrow) std::uint8_t[size.configImageSize]};
    if (!buffer)
        return false;
    CUpti_Profiler_Host_GetConfigImage_Params image{};
    image.structSize = CUpti_Profiler_Host_GetConfigImage_Params_STRUCT_SIZE;
    image.pHostObject = host;
    image.configImageSize = size.configImageSize;
    image.pConfigImage = buffer.get();
    if (!report("config_read", cuptiProfilerHostGetConfigImage(&image)))
        return false;
    CUpti_Profiler_Host_GetNumOfPasses_Params passes{};
    passes.structSize = CUpti_Profiler_Host_GetNumOfPasses_Params_STRUCT_SIZE;
    passes.configImageSize = size.configImageSize;
    passes.pConfigImage = buffer.get();
    if (!report("passes", cuptiProfilerHostGetNumOfPasses(&passes)))
        return false;
    std::printf("config_bytes=%zu passes=%zu device_scope=%d\n", size.configImageSize, passes.numOfPasses, deviceWide);
    return deviceWide && passes.numOfPasses == 1 && (!live || sampleDevice(ordinal, host, names, image));
}

bool checkMetrics(std::size_t ordinal, const std::uint8_t* availability, bool live) {
    CUpti_Device_GetChipName_Params chip{};
    chip.structSize = CUpti_Device_GetChipName_Params_STRUCT_SIZE;
    chip.deviceIndex = ordinal;
    if (!report("chip_name", cuptiDeviceGetChipName(&chip)) || !chip.pChipName)
        return false;
    std::printf("chip=%s\n", chip.pChipName);
    CUpti_Profiler_Host_Initialize_Params init{};
    init.structSize = CUpti_Profiler_Host_Initialize_Params_STRUCT_SIZE;
    init.profilerType = CUPTI_PROFILER_TYPE_PM_SAMPLING;
    init.pChipName = chip.pChipName;
    init.pCounterAvailabilityImage = availability;
    if (!report("host_initialize", cuptiProfilerHostInitialize(&init)))
        return false;
    const bool ok = buildConfig(init.pHostObject, ordinal, live);
    CUpti_Profiler_Host_Deinitialize_Params done{};
    done.structSize = CUpti_Profiler_Host_Deinitialize_Params_STRUCT_SIZE;
    done.pHostObject = init.pHostObject;
    return report("host_deinitialize", cuptiProfilerHostDeinitialize(&done)) && ok;
}

bool query(CUdevice device, std::size_t ordinal, bool metrics, bool live) {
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
           request.counterAvailabilityImageSize == size && (!metrics || checkMetrics(ordinal, image.get(), live));
}
} // namespace

int main(int argc, char** argv) {
    const bool metrics = argc == 2 && std::string_view(argv[1]) == "--metrics";
    const bool live = argc == 3 && std::string_view(argv[1]) == "--sample";
    if (argc != 1 && !metrics && !live)
        return 2;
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
            std::printf("luid=%llu node_mask=%u qpc_hz=%lld\n", luid, mask, hz.QuadPart);
        }
        available &= query(device, static_cast<std::size_t>(i), metrics || live, live);
    }
    CUpti_Profiler_DeInitialize_Params done{};
    done.structSize = CUpti_Profiler_DeInitialize_Params_STRUCT_SIZE;
    if (!report("deinitialize", cuptiProfilerDeInitialize(&done)))
        return 2;
    return available ? 0 : 1;
}
