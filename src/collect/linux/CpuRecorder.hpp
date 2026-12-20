#pragma once

#include "collect/CpuCapture.hpp"
#include "collect/WorkloadCaptureStatus.hpp"
#include "collect/linux/HardwareSampler.hpp"
#include "collect/linux/WorkloadOptions.hpp"
#include "core/CpuHistory.hpp"
#include "core/CpuStackHistory.hpp"
#include "core/SamplingInterval.hpp"

#include <atomic>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace procglass {

// The pollable notification coalesces updates. Each reader receives an independent history.
class WorkloadHistory;
class CpuRecorder {
  public:
    static std::expected<std::unique_ptr<CpuRecorder>, std::string> start(bool workloads = false,
                                                                          const GraphLayout& layout = {},
                                                                          WorkloadOptions options = {},
                                                                          bool nvidiaCounters = false);
    void setNvidiaCounters(bool enabled);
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
    void applyLayout(TrackingSources* inFlight = nullptr);
    void publish();
    void releasePublication(std::unique_lock<std::mutex>& lock);
    int timer_{-1};
    int control_{-1};
    std::atomic<int> requestedStep_{SamplingInterval{}.step()};
    std::atomic<bool> nvidiaCounters_{}, countersChanged_{};
    int ready_{-1};
    HardwareSampler sampler_;
    std::mutex layoutMutex_;
    TrackingSources requestedTracking_;
    std::optional<TrackingSources> retained_;

    // Only the collector writes live history. The desktop can hold the published copy
    // across a page fault without delaying another observation.
    TrackingSources activeTracking_, continuousWorkSources_, continuousServiceSources_;
    CpuCapture capture_;
    std::unique_ptr<WorkloadSampler> workloads_;
    std::mutex publicationMutex_;
    CpuSnapshot published_;
    std::unique_ptr<WorkloadHistory> publishedWorkloads_;
    std::atomic<bool> publicationPending_{}, failed_{};
    std::thread worker_;
};

} // namespace procglass
