// Standalone Windows SDK diagnostic. Never start, configure or reserve a profiler session.
#include <cuda.h>
#include <cupti_pmsampling.h>
#include <cupti_profiler_target.h>
#include <cupti_version.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <new>

namespace {
bool report(const char* operation, CUptiResult code) {
    const char* message{};
    cuptiGetResultString(code, &message);
    std::printf("%s=%d (%s)\n", operation, static_cast<int>(code), message ? message : "unknown");
    return code == CUPTI_SUCCESS;
}

bool query(CUdevice device, std::size_t ordinal) {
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
           request.counterAvailabilityImageSize == size;
}
} // namespace

int main() {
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
        available &= query(device, static_cast<std::size_t>(i));
    }
    CUpti_Profiler_DeInitialize_Params done{};
    done.structSize = CUpti_Profiler_DeInitialize_Params_STRUCT_SIZE;
    if (!report("deinitialize", cuptiProfilerDeInitialize(&done)))
        return 2;
    return available ? 0 : 1;
}
