#pragma once
#include "collect/CpuCapture.hpp"
#include "collect/WorkloadCaptureStatus.hpp"
#include "core/WorkloadHistory.hpp"
#include <bitset>
#include <expected>
#include <filesystem>
#include <memory>

namespace procglass::windows {
struct ProcessCoverage;
// Optional synchronous diagnostics on the recording thread. The observer may only borrow the scan.
using ProcessObserver = void (*)(const ProcessCoverage&);
// Scheduled times for diagnostics. Never use these in place of observations.
struct RecorderDeadlines {
    Milliseconds hardware{-1}, processes{-1};
};
struct RecorderStatistics {
#ifdef PROCGLASS_WINDOWS_NVIDIA
    bool nvidiaActive{};
    std::uint64_t nvidiaAttempts{}, nvidiaSuspends{}, nvidiaResumes{};
#endif
    std::uint64_t timerWakes{}, scans{}, snapshots{}, missed{}, accessDenied{}, discovered{};
    // Submitted background requests, independent of OS thread scheduling.
    std::uint64_t pathBatches{}, gpuBatches{}, gpuOverruns{};
    std::array<unsigned, 64> scanMilliseconds{}; // Last bin includes longer scans.
};
class Recorder {
  public:
    static constexpr Milliseconds processPeriod(bool fast) {
        return Milliseconds{fast ? 100 : 500};
    }
    static constexpr unsigned processFrames(bool fast) {
        return static_cast<unsigned>(1 + WorkloadHistory::retention / processPeriod(fast));
    }
    [[nodiscard]] RecorderStatistics statistics() const;
    // Sample the same monotonic clock as the recorder for external workload logs.
    [[nodiscard]] Milliseconds elapsed() const;

    [[nodiscard]] static std::expected<std::unique_ptr<Recorder>, std::string>
    start(bool workloads, const GraphLayout& layout = {}, SamplingInterval interval = {}, bool fast = false,
          ProcessObserver observer = nullptr, std::filesystem::path profileCache = {});
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    [[nodiscard]] const DeviceNames& devices() const;
    [[nodiscard]] WorkloadCaptureStatus workloadCaptureStatus() const;
    // A borrowed, coalescing Win32 event handle. readLatest acknowledges it.
    [[nodiscard]] void* notification() const;
    void setSamplingInterval(SamplingInterval interval);
    void setFastWorkloads(bool fast);
#ifdef PROCGLASS_WINDOWS_NVIDIA
    // Permission to ask applies only to this initial attempt. A later
    // graph change, resume or manual toggle starts with ordinary access.
    void setNvidiaCounters(bool enabled, bool askOnDenial = false);
#ifdef PROCGLASS_WINDOWS_SAMPLER
    // Only installed live desktops and the explicit scheduled diagnostic
    // opt into task discovery. Headless probes keep ordinary access.
    void discoverNvidiaTask();
    void configureNvidiaTask(NvidiaTaskAction action);
    // One explicit user action, valid only for the current failed selection.
    [[nodiscard]] bool requestNvidiaElevation();
#endif
#ifdef PROCGLASS_WINDOWS_GENERATED
    // Read-only compatibility check. Never reserves the profiler or loads a profile.
    [[nodiscard]] std::bitset<GpuPercentages::capacity> compatibleNvidiaAdapters() const;
    [[nodiscard]] bool canOfferNvidiaProfile() const {
        return compatibleNvidiaAdapters().any();
    }
#endif
#endif
    void setGraphLayout(const GraphLayout& layout);
    [[nodiscard]] bool readLatest(CpuSnapshot& destination, bool includeHardware = true,
                                  WorkloadHistory* workloads = nullptr, bool includeTrayHardware = false,
                                  RecorderDeadlines* deadlines = nullptr);
    // The callback sees a borrowed view for the duration of this synchronous call.
    // Optional deadlines describe that same view. Inspection leaves notification() signaled if it was set.
    void inspectWorkloads(void* context, void (*inspect)(void*, const WorkloadHistory&),
                          RecorderDeadlines* deadlines = nullptr);

  private:
    struct State;
    Recorder(bool workloads, const GraphLayout& layout, SamplingInterval interval, bool fast);
    std::unique_ptr<State> state_;
};
} // namespace procglass::windows
