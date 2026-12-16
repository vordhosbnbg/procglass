// Standalone Windows SDK diagnostic. Never start, configure or reserve a profiler session.
#include <cuda.h>
#include <cupti_pmsampling.h>
#include <cupti_profiler_host.h>
#include <cupti_profiler_target.h>
#include <cupti_target.h>
#include <cupti_version.h>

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

// Scheduling a host-side configuration does not reserve the device or start sampling.
bool buildConfig(CUpti_Profiler_Host_Object* host) {
    const char* names[]{"sm__thread_inst_executed_pred_on_realtime.sum", "dram__bytes.sum"};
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
    metrics.ppMetricNames = names;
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
    return deviceWide && passes.numOfPasses == 1;
}

bool checkMetrics(std::size_t ordinal, const std::uint8_t* availability) {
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
    const bool ok = buildConfig(init.pHostObject);
    CUpti_Profiler_Host_Deinitialize_Params done{};
    done.structSize = CUpti_Profiler_Host_Deinitialize_Params_STRUCT_SIZE;
    done.pHostObject = init.pHostObject;
    return report("host_deinitialize", cuptiProfilerHostDeinitialize(&done)) && ok;
}

bool query(CUdevice device, std::size_t ordinal, bool metrics) {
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
           request.counterAvailabilityImageSize == size && (!metrics || checkMetrics(ordinal, image.get()));
}
} // namespace

int main(int argc, char** argv) {
    const bool metrics = argc == 2 && std::string_view(argv[1]) == "--metrics";
    if (argc != 1 && !metrics)
        return 2;
    int count{};
    unsigned version{};
    if (cuInit(0) != CUDA_SUCCESS || cuDeviceGetCount(&count) != CUDA_SUCCESS || count < 1 ||
        !report("cupti_version", cuptiGetVersion(&version)))
        return 2;
    std::printf("devices=%d version=%u\n", count, version);
    CUpti_Profiler_Initialize_Params init{};
    init.structSize = CUpti_Profiler_Initialize_Params_STRUCT_SIZE;
    if (!report("initialize", cuptiProfilerInitialize(&init)))
        return 2;
    bool available = true;
    for (int i = 0; i < count; ++i) {
        CUdevice device{};
        char name[256]{}, bus[32]{};
        if (cuDeviceGet(&device, i) != CUDA_SUCCESS || cuDeviceGetName(name, sizeof(name), device) != CUDA_SUCCESS ||
            cuDeviceGetPCIBusId(bus, sizeof(bus), device) != CUDA_SUCCESS) {
            available = false;
            continue;
        }
        std::printf("device=%d name=%s pci=%s\n", i, name, bus);
        available &= query(device, static_cast<std::size_t>(i), metrics);
    }
    CUpti_Profiler_DeInitialize_Params done{};
    done.structSize = CUpti_Profiler_DeInitialize_Params_STRUCT_SIZE;
    if (!report("deinitialize", cuptiProfilerDeInitialize(&done)))
        return 2;
    return available ? 0 : 1;
}
