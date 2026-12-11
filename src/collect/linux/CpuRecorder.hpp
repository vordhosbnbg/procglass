#pragma once

#include "collect/linux/HardwareSampler.hpp"
#include "collect/linux/SystemCpu.hpp"
#include "collect/linux/WorkloadCaptureStatus.hpp"
#include "collect/linux/WorkloadOptions.hpp"
#include "core/CpuHistory.hpp"
#include "core/CpuStackHistory.hpp"
#include "core/SamplingInterval.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

namespace procglass {

struct CpuSnapshot {
    static constexpr Milliseconds retention = std::chrono::minutes(5);
    CpuHistory history{1 + retention / SamplingInterval{}.duration()};
    HardwareHistory hardware{1 + retention / SamplingInterval{}.duration()};
    CpuStackHistory stacks;
    DeviceNames devices;
    Milliseconds end{};
    void publishTo(CpuSnapshot& destination, bool includeHardware, bool includeTrayHardware = false) const;
};

// All times are elapsed since capture start. Linux boot time includes suspend.
class CpuCapture {
  public:
    explicit CpuCapture(DeviceNames devices = {}, long ticksPerSecond = 0);
    void retainSources(const TrackingSources& sources, HardwareReading* inFlight = nullptr);
    void observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters,
                 const HardwareReading& hardware = {}, SamplingInterval interval = {},
                 std::span<const std::optional<CpuCounters>> logical = {});
    void observeTemperatures(Milliseconds boot, Milliseconds awake, Temperatures readings,
                             const TrackingSources& sources, Milliseconds period, bool disksDue = true);
    [[nodiscard]] const CpuSnapshot& snapshot() const {
        return snapshot_;
    }

  private:
    void appendStack(Milliseconds end, std::span<const std::optional<CpuCounters>> logical);
    LogicalCpuCounters previousLogical_;
    std::vector<std::uint8_t> units_;
    CpuSnapshot snapshot_;
    unsigned defaultDisk_{missingDevice}, defaultInterface_{missingDevice};
    long ticksPerSecond_;
    HardwareReading previousHardware_;
    struct TemperatureClock {
        Milliseconds lastBoot{-1}, lastAwake{}, lastPeriod{};
        TemperatureTiming advance(Milliseconds boot, Milliseconds awake, Milliseconds period);
    } fastThermals_, diskThermals_;
    SamplingInterval previousInterval_;
    Milliseconds lastAwake_{};
    std::optional<CpuCounters> previous_;
};

// The pollable notification coalesces updates. Each reader receives an independent history.
class WorkloadHistory;
class CpuRecorder {
  public:
    static std::expected<std::unique_ptr<CpuRecorder>, std::string>
    start(bool workloads = false, const GraphLayout& layout = {}, WorkloadOptions options = {});
    void setGraphLayout(const GraphLayout& layout);
    ~CpuRecorder();
    void setSamplingInterval(SamplingInterval interval);
    CpuRecorder(const CpuRecorder&) = delete;
    CpuRecorder& operator=(const CpuRecorder&) = delete;
    [[nodiscard]] int notificationFd() const {
        return ready_;
    }
    [[nodiscard]] const DeviceNames& devices() const {
        return sampler_.devices();
    }
    [[nodiscard]] WorkloadCaptureStatus workloadCaptureStatus() const;
    [[nodiscard]] bool readLatest(CpuSnapshot& destination, bool includeHardware = true,
                                  WorkloadHistory* workloads = nullptr, bool includeTrayHardware = false);
    // The inspection is synchronous. Copy any results that must outlive the call.
    void inspectWorkloads(void* context, void (*inspect)(void*, const WorkloadHistory&));

  private:
    struct WorkloadSampler;
    CpuRecorder(bool workloads, const GraphLayout& layout, WorkloadOptions options);
    void collect();
    int timer_{-1};
    int control_{-1};
    std::atomic<int> requestedStep_{SamplingInterval{}.step()};
    int ready_{-1};
    std::mutex mutex_;
    HardwareSampler sampler_;
    TrackingSources requestedTracking_, continuousWorkSources_, continuousServiceSources_;
    std::optional<TrackingSources> inFlight_, workInFlight_, serviceInFlight_;
    CpuCapture capture_;
    std::unique_ptr<WorkloadSampler> workloads_;
    bool failed_{};
    std::thread worker_;
};

} // namespace procglass
