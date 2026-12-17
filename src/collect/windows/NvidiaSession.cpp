#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "collect/windows/NvidiaSession.hpp"
#include "collect/windows/NvidiaPm.hpp"
#include <cuda.h>
#include <cupti_activity.h>
#include <cupti_pmsampling.h>
#include <cupti_profiler_host.h>
#include <cupti_profiler_target.h>
#include <cupti_target.h>
#include <cupti_version.h>
#include <windows.h>

#include <array>
#include <chrono>
#include <memory>
#include <new>
#include <string_view>
#include <thread>

namespace procglass::windows::detail {
namespace {
struct Library {
    HMODULE handle;
    explicit Library(const wchar_t* path, DWORD flags) : handle(LoadLibraryExW(path, nullptr, flags)) {}
    Library(const Library&) = delete;
    ~Library() {
        if (handle)
            FreeLibrary(handle);
    }
    template <class T> T lookup(const char* name) const {
        return handle ? reinterpret_cast<T>(GetProcAddress(handle, name)) : nullptr;
    }
};

// Resolve the locally configured SDK only on explicit opt-in. The default
// recorder and an SDK build without runtime files must both start normally.
struct Session {
    Library driver{L"nvcuda.dll", LOAD_LIBRARY_SEARCH_SYSTEM32};
    Library profiler{PROCGLASS_CUPTI_PATH, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32};
    bool ready{true};
    template <class T> T load(const Library& library, const char* name) {
        auto fn = library.lookup<T>(name);
        ready &= fn != nullptr;
        return fn;
    }
#define PROCGLASS_BIND(lib, name) decltype(&::name) name = load<decltype(&::name)>(lib, #name)
    PROCGLASS_BIND(driver, cuInit);
    PROCGLASS_BIND(driver, cuDeviceGetCount);
    PROCGLASS_BIND(driver, cuDeviceGet);
    PROCGLASS_BIND(driver, cuDeviceGetLuid);
    PROCGLASS_BIND(driver, cuDeviceGetName);
    PROCGLASS_BIND(driver, cuDeviceGetAttribute);
    PROCGLASS_BIND(profiler, cuptiGetVersion);
    PROCGLASS_BIND(profiler, cuptiGetTimestamp);
    PROCGLASS_BIND(profiler, cuptiProfilerInitialize);
    PROCGLASS_BIND(profiler, cuptiProfilerDeInitialize);
    PROCGLASS_BIND(profiler, cuptiProfilerDeviceSupported);
    PROCGLASS_BIND(profiler, cuptiDeviceGetChipName);
    PROCGLASS_BIND(profiler, cuptiProfilerHostInitialize);
    PROCGLASS_BIND(profiler, cuptiProfilerHostDeinitialize);
    PROCGLASS_BIND(profiler, cuptiProfilerHostGetMetricProperties);
    PROCGLASS_BIND(profiler, cuptiProfilerHostConfigAddMetrics);
    PROCGLASS_BIND(profiler, cuptiProfilerHostGetConfigImageSize);
    PROCGLASS_BIND(profiler, cuptiProfilerHostGetConfigImage);
    PROCGLASS_BIND(profiler, cuptiProfilerHostGetNumOfPasses);
    PROCGLASS_BIND(profiler, cuptiProfilerHostEvaluateToGpuValues);
    PROCGLASS_BIND(profiler, cuptiPmSamplingGetCounterAvailability);
    PROCGLASS_BIND(profiler, cuptiPmSamplingEnable);
    PROCGLASS_BIND(profiler, cuptiPmSamplingDisable);
    PROCGLASS_BIND(profiler, cuptiPmSamplingSetConfig);
    PROCGLASS_BIND(profiler, cuptiPmSamplingGetCounterDataSize);
    PROCGLASS_BIND(profiler, cuptiPmSamplingCounterDataImageInitialize);
    PROCGLASS_BIND(profiler, cuptiPmSamplingStart);
    PROCGLASS_BIND(profiler, cuptiPmSamplingStop);
    PROCGLASS_BIND(profiler, cuptiPmSamplingDecodeData);
    PROCGLASS_BIND(profiler, cuptiPmSamplingGetCounterDataInfo);
    PROCGLASS_BIND(profiler, cuptiPmSamplingCounterDataGetSampleInfo);
#undef PROCGLASS_BIND

    using Buffer = std::unique_ptr<std::uint8_t[]>;
    static Buffer buffer(std::size_t bytes) {
        return bytes && bytes <= 16 * 1024 * 1024 ? Buffer{new (std::nothrow) std::uint8_t[bytes]} : nullptr;
    }
    Buffer availability, configuration, counters;
    std::array<const char*, 2> names{"sm__thread_inst_executed_pred_on_realtime.sum", "dram__bytes.sum"};
    CUpti_Profiler_Host_Object* host{};
    CUpti_PmSampling_Object* session{};
    CUpti_PmSampling_CounterDataImage_Initialize_Params image{};
    bool initialized{}, running{};
    std::size_t cursor{};
    std::uint64_t last{};
    ~Session() {
        if (running) {
            CUpti_PmSampling_Stop_Params p{};
            p.structSize = CUpti_PmSampling_Stop_Params_STRUCT_SIZE;
            p.pPmSamplingObject = session;
            cuptiPmSamplingStop(&p);
        }
        if (session) {
            CUpti_PmSampling_Disable_Params p{};
            p.structSize = CUpti_PmSampling_Disable_Params_STRUCT_SIZE;
            p.pPmSamplingObject = session;
            cuptiPmSamplingDisable(&p);
        }
        if (host) {
            CUpti_Profiler_Host_Deinitialize_Params p{};
            p.structSize = CUpti_Profiler_Host_Deinitialize_Params_STRUCT_SIZE;
            p.pHostObject = host;
            cuptiProfilerHostDeinitialize(&p);
        }
        if (initialized) {
            CUpti_Profiler_DeInitialize_Params p{};
            p.structSize = CUpti_Profiler_DeInitialize_Params_STRUCT_SIZE;
            cuptiProfilerDeInitialize(&p);
        }
    }

    bool open(std::uint64_t luid) {
        unsigned version{};
        int count{};
        if (!luid || !ready || cuptiGetVersion(&version) != CUPTI_SUCCESS || version != 130400 ||
            cuInit(0) != CUDA_SUCCESS || cuDeviceGetCount(&count) != CUDA_SUCCESS)
            return false;
        int selected = -1;
        CUdevice device{};
        for (int i = 0; i < count; ++i) {
            CUdevice candidate{};
            std::uint64_t id{};
            unsigned mask{};
            if (cuDeviceGet(&candidate, i) != CUDA_SUCCESS ||
                cuDeviceGetLuid(reinterpret_cast<char*>(&id), &mask, candidate) != CUDA_SUCCESS || id != luid)
                continue;
            if (mask != 1 || selected >= 0)
                return false;
            device = candidate;
            selected = i;
        }
        char name[256]{};
        int sms{}, busWidth{}, memory{};
        if (selected < 0 || cuDeviceGetName(name, sizeof(name), device) != CUDA_SUCCESS ||
            std::string_view(name) != "NVIDIA GeForce RTX 3080 Ti" ||
            cuDeviceGetAttribute(&sms, CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT, device) != CUDA_SUCCESS ||
            cuDeviceGetAttribute(&busWidth, CU_DEVICE_ATTRIBUTE_GLOBAL_MEMORY_BUS_WIDTH, device) != CUDA_SUCCESS ||
            cuDeviceGetAttribute(&memory, CU_DEVICE_ATTRIBUTE_MEMORY_CLOCK_RATE, device) != CUDA_SUCCESS || sms != 80 ||
            busWidth != 384 || memory != 9'501'000)
            return false;
        CUpti_Profiler_Initialize_Params init{};
        init.structSize = CUpti_Profiler_Initialize_Params_STRUCT_SIZE;
        if (cuptiProfilerInitialize(&init) != CUPTI_SUCCESS)
            return false;
        initialized = true;
        CUpti_Profiler_DeviceSupported_Params support{};
        support.structSize = CUpti_Profiler_DeviceSupported_Params_STRUCT_SIZE;
        support.cuDevice = device;
        support.api = CUPTI_PROFILER_PM_SAMPLING;
        if (cuptiProfilerDeviceSupported(&support) != CUPTI_SUCCESS ||
            support.isSupported != CUPTI_PROFILER_CONFIGURATION_SUPPORTED)
            return false;
        return configure(static_cast<std::size_t>(selected));
    }

    bool configure(std::size_t ordinal) {
        CUpti_PmSampling_GetCounterAvailability_Params request{};
        request.structSize = CUpti_PmSampling_GetCounterAvailability_Params_STRUCT_SIZE;
        request.deviceIndex = ordinal;
        if (cuptiPmSamplingGetCounterAvailability(&request) != CUPTI_SUCCESS)
            return false;
        const auto size = request.counterAvailabilityImageSize;
        availability = buffer(size);
        if (!availability)
            return false;
        request.pCounterAvailabilityImage = availability.get();
        if (cuptiPmSamplingGetCounterAvailability(&request) != CUPTI_SUCCESS ||
            size != request.counterAvailabilityImageSize)
            return false;
        CUpti_Device_GetChipName_Params chip{};
        chip.structSize = CUpti_Device_GetChipName_Params_STRUCT_SIZE;
        chip.deviceIndex = ordinal;
        if (cuptiDeviceGetChipName(&chip) != CUPTI_SUCCESS || !chip.pChipName ||
            std::string_view(chip.pChipName) != "GA102")
            return false;
        CUpti_Profiler_Host_Initialize_Params create{};
        create.structSize = CUpti_Profiler_Host_Initialize_Params_STRUCT_SIZE;
        create.profilerType = CUPTI_PROFILER_TYPE_PM_SAMPLING;
        create.pChipName = chip.pChipName;
        create.pCounterAvailabilityImage = availability.get();
        if (cuptiProfilerHostInitialize(&create) != CUPTI_SUCCESS)
            return false;
        host = create.pHostObject;
        for (auto name : names) {
            CUpti_Profiler_Host_GetMetricProperties_Params property{};
            property.structSize = CUpti_Profiler_Host_GetMetricProperties_Params_STRUCT_SIZE;
            property.pHostObject = host;
            property.pMetricName = name;
            property.metricCollectionScope = CUPTI_METRIC_COLLECTION_SCOPE_INVALID;
            if (cuptiProfilerHostGetMetricProperties(&property) != CUPTI_SUCCESS ||
                property.metricCollectionScope != CUPTI_METRIC_COLLECTION_SCOPE_DEVICE)
                return false;
        }
        CUpti_Profiler_Host_ConfigAddMetrics_Params metrics{};
        metrics.structSize = CUpti_Profiler_Host_ConfigAddMetrics_Params_STRUCT_SIZE;
        metrics.pHostObject = host;
        metrics.ppMetricNames = names.data();
        metrics.numMetrics = names.size();
        if (cuptiProfilerHostConfigAddMetrics(&metrics) != CUPTI_SUCCESS)
            return false;
        CUpti_Profiler_Host_GetConfigImageSize_Params length{};
        length.structSize = CUpti_Profiler_Host_GetConfigImageSize_Params_STRUCT_SIZE;
        length.pHostObject = host;
        if (cuptiProfilerHostGetConfigImageSize(&length) != CUPTI_SUCCESS)
            return false;
        configuration = buffer(length.configImageSize);
        if (!configuration)
            return false;
        CUpti_Profiler_Host_GetConfigImage_Params config{};
        config.structSize = CUpti_Profiler_Host_GetConfigImage_Params_STRUCT_SIZE;
        config.pHostObject = host;
        config.configImageSize = length.configImageSize;
        config.pConfigImage = configuration.get();
        if (cuptiProfilerHostGetConfigImage(&config) != CUPTI_SUCCESS ||
            config.configImageSize != length.configImageSize)
            return false;
        CUpti_Profiler_Host_GetNumOfPasses_Params passes{};
        passes.structSize = CUpti_Profiler_Host_GetNumOfPasses_Params_STRUCT_SIZE;
        passes.configImageSize = config.configImageSize;
        passes.pConfigImage = config.pConfigImage;
        if (cuptiProfilerHostGetNumOfPasses(&passes) != CUPTI_SUCCESS || passes.numOfPasses != 1)
            return false;
        return enable(ordinal, config.configImageSize);
    }
    bool enable(std::size_t ordinal, std::size_t bytes) {
        CUpti_PmSampling_Enable_Params enable{};
        enable.structSize = CUpti_PmSampling_Enable_Params_STRUCT_SIZE;
        enable.deviceIndex = ordinal;
        if (cuptiPmSamplingEnable(&enable) != CUPTI_SUCCESS)
            return false;
        session = enable.pPmSamplingObject;
        CUpti_PmSampling_SetConfig_Params config{};
        config.structSize = CUpti_PmSampling_SetConfig_Params_STRUCT_SIZE;
        config.pPmSamplingObject = session;
        config.configSize = bytes;
        config.pConfig = configuration.get();
        config.hardwareBufferSize = 4 * 1024 * 1024;
        config.samplingInterval = 100'000'000;
        config.triggerMode = CUPTI_PM_SAMPLING_TRIGGER_MODE_GPU_TIME_INTERVAL;
        config.hwBufferAppendMode = CUPTI_PM_SAMPLING_HARDWARE_BUFFER_APPEND_MODE_KEEP_OLDEST;
        if (cuptiPmSamplingSetConfig(&config) != CUPTI_SUCCESS)
            return false;
        CUpti_PmSampling_GetCounterDataSize_Params size{};
        size.structSize = CUpti_PmSampling_GetCounterDataSize_Params_STRUCT_SIZE;
        size.pPmSamplingObject = session;
        size.pMetricNames = names.data();
        size.numMetrics = names.size();
        size.maxSamples = 128;
        if (cuptiPmSamplingGetCounterDataSize(&size) != CUPTI_SUCCESS)
            return false;
        counters = buffer(size.counterDataSize);
        if (!counters)
            return false;
        image.structSize = CUpti_PmSampling_CounterDataImage_Initialize_Params_STRUCT_SIZE;
        image.pPmSamplingObject = session;
        image.counterDataSize = size.counterDataSize;
        image.pCounterData = counters.get();
        if (cuptiPmSamplingCounterDataImageInitialize(&image) != CUPTI_SUCCESS)
            return false;
        CUpti_PmSampling_Start_Params start{};
        start.structSize = CUpti_PmSampling_Start_Params_STRUCT_SIZE;
        start.pPmSamplingObject = session;
        running = cuptiPmSamplingStart(&start) == CUPTI_SUCCESS;
        return running;
    }

    bool drain(const CaptureClock& clock, NvidiaPm& mapper, const PmPublish& publish) {
        CUpti_PmSampling_DecodeData_Params decode{};
        decode.structSize = CUpti_PmSampling_DecodeData_Params_STRUCT_SIZE;
        decode.pPmSamplingObject = session;
        decode.pCounterDataImage = counters.get();
        decode.counterDataImageSize = image.counterDataSize;
        if (cuptiPmSamplingDecodeData(&decode) != CUPTI_SUCCESS || decode.overflow ||
            decode.decodeStopReason != CUPTI_PM_SAMPLING_DECODE_STOP_REASON_END_OF_RECORDS)
            return false;
        CUpti_PmSampling_GetCounterDataInfo_Params info{};
        info.structSize = CUpti_PmSampling_GetCounterDataInfo_Params_STRUCT_SIZE;
        info.pCounterDataImage = counters.get();
        info.counterDataImageSize = image.counterDataSize;
        if (cuptiPmSamplingGetCounterDataInfo(&info) != CUPTI_SUCCESS || info.numCompletedSamples < cursor ||
            info.numCompletedSamples > info.numPopulatedSamples || info.numPopulatedSamples > 128)
            return false;
        std::array<GpuCounterInterval, 128> rows;
        std::size_t count{};
        std::uint64_t delivery{};
        if (cuptiGetTimestamp(&delivery) != CUPTI_SUCCESS)
            return false;
        const auto now = clock.now();
        for (; cursor < info.numCompletedSamples; ++cursor) {
            CUpti_PmSampling_CounterData_GetSampleInfo_Params stamp{};
            stamp.structSize = CUpti_PmSampling_CounterData_GetSampleInfo_Params_STRUCT_SIZE;
            stamp.pPmSamplingObject = session;
            stamp.pCounterDataImage = counters.get();
            stamp.counterDataImageSize = image.counterDataSize;
            stamp.sampleIndex = cursor;
            if (cuptiPmSamplingCounterDataGetSampleInfo(&stamp) != CUPTI_SUCCESS || !stamp.endTimestamp ||
                stamp.endTimestamp > delivery || stamp.endTimestamp <= last)
                return false;
            const auto prior = std::exchange(last, stamp.endTimestamp);
            if (!prior)
                continue;
            double values[2]{};
            CUpti_Profiler_Host_EvaluateToGpuValues_Params read{};
            read.structSize = CUpti_Profiler_Host_EvaluateToGpuValues_Params_STRUCT_SIZE;
            read.pHostObject = host;
            read.pCounterDataImage = counters.get();
            read.counterDataImageSize = image.counterDataSize;
            read.rangeIndex = cursor;
            read.ppMetricNames = names.data();
            read.numMetrics = names.size();
            read.pMetricValues = values;
            if (cuptiProfilerHostEvaluateToGpuValues(&read) != CUPTI_SUCCESS)
                return false;
            const auto row =
                mapper.accept(now, delivery, {stamp.startTimestamp, stamp.endTimestamp, values[0], values[1]});
            if (!row)
                return false;
            rows[count++] = *row;
        }
        if (!last || delivery - last > 300'000'000)
            return false;
        if (cursor >= 96 && cursor == info.numPopulatedSamples) {
            if (cuptiPmSamplingCounterDataImageInitialize(&image) != CUPTI_SUCCESS)
                return false;
            cursor = 0;
        }
        return publish(std::span(rows).first(count));
    }
};
} // namespace

NvidiaIssue runNvidiaSession(const CaptureClock& clock, PmAdapter adapter, const std::filesystem::path&,
                             const PmPublish& publish) {
    const auto luid = adapter.luid;
    using namespace std::chrono;
    Session session;
    if (!session.open(luid))
        return NvidiaIssue::startupFailed;
    std::uint64_t start{};
    if (session.cuptiGetTimestamp(&start) != CUPTI_SUCCESS)
        return NvidiaIssue::interrupted;
    const auto anchor = clock.now();
    NvidiaPm mapper(anchor, start);
    auto next = steady_clock::now() + 115ms;
    for (;;) {
        std::this_thread::sleep_until(next);
        if (!session.drain(clock, mapper, publish))
            return NvidiaIssue::interrupted;
        next += (1 + (steady_clock::now() - next) / 100ms) * 100ms;
    }
}
} // namespace procglass::windows::detail
