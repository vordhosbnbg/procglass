#pragma once
#include "collect/AttributionCapture.hpp"
#include "core/SamplingInterval.hpp"

namespace procglass {
struct SamplesDue {
    std::optional<Milliseconds> hardware, workloads, services, gpuUsage, gpuMemory;
};

// Deadlines use elapsed capture time. A late wake takes one reading per due source.
class CaptureSchedule {
  public:
    explicit CaptureSchedule(bool workloads, std::optional<Milliseconds> period = AttributionCapture::cadence,
                             std::optional<Milliseconds> servicePeriod = AttributionCapture::cadence,
                             bool gpuClients = false)
        : workloadsEnabled_(workloads), gpuClients_(workloads && gpuClients), workloadPeriod_(period),
          servicePeriod_(servicePeriod),
          gpuUsagePeriod_(gpuUsagePeriod(servicePeriod.value_or(AttributionCapture::cadence))),
          gpuMemoryPeriod_(gpuMemoryPeriod(servicePeriod.value_or(AttributionCapture::cadence))),
          nextGpuMemory_(gpuMemoryOffset(servicePeriod.value_or(AttributionCapture::cadence))) {}
    void setInterval(SamplingInterval interval, Milliseconds now) {
        if (interval != interval_) {
            interval_ = interval;
            if (lastHardware_)
                nextHardware_ = std::max(now, *lastHardware_ + interval.duration());
        }
    }
    void setWorkloadPeriod(Milliseconds period, Milliseconds now) {
        if (!workloadPeriod_ || *workloadPeriod_ == period || period <= Milliseconds::zero())
            return;
        workloadPeriod_ = period;
        if (lastWorkload_) {
            // Keep the 100 and 500 ms grids aligned to the capture origin.
            // A control wake must never resample the most recent deadline.
            const auto earliest = std::max(now, *lastWorkload_ + Milliseconds{1});
            nextWorkload_ = (earliest + period - Milliseconds{1}) / period * period;
        }
    }
    void setServicePeriod(Milliseconds period, Milliseconds now) {
        if (servicePeriod_ == period)
            return;
        const auto retime = [now](Milliseconds& next, Milliseconds& old, Milliseconds period,
                                  Milliseconds phaseChange = {}) {
            next = std::max(now, next - old + period + phaseChange);
            old = period;
        };
        const auto memoryPhaseChange =
            gpuMemoryOffset(period) - gpuMemoryOffset(servicePeriod_.value_or(AttributionCapture::cadence));
        if (servicePeriod_)
            retime(nextService_, *servicePeriod_, period);
        else {
            nextService_ = now;
            servicePeriod_ = period;
        }
        retime(nextGpuUsage_, gpuUsagePeriod_, gpuUsagePeriod(period));
        retime(nextGpuMemory_, gpuMemoryPeriod_, gpuMemoryPeriod(period), memoryPhaseChange);
    }
    [[nodiscard]] Milliseconds memoryPeriod() const {
        return gpuMemoryPeriod_;
    }
    [[nodiscard]] Milliseconds nextDeadline() const {
        auto next = workloadsEnabled_ && servicePeriod_ ? std::min(nextHardware_, nextService_) : nextHardware_;
        if (workloadsEnabled_ && workloadPeriod_)
            next = std::min(next, nextWorkload_);
        return gpuClients_ ? std::min({next, nextGpuUsage_, nextGpuMemory_}) : next;
    }
    [[nodiscard]] SamplesDue takeDue(Milliseconds now) {
        const auto take = [now](Milliseconds& next, Milliseconds period) -> std::optional<Milliseconds> {
            if (now < next)
                return {};
            const auto due = next + ((now - next) / period) * period;
            next = due + period;
            return due;
        };
        SamplesDue due;
        due.hardware = take(nextHardware_, interval_.duration());
        if (due.hardware)
            lastHardware_ = *due.hardware;
        if (workloadsEnabled_) {
            if (workloadPeriod_)
                due.workloads = take(nextWorkload_, *workloadPeriod_);
            if (due.workloads)
                lastWorkload_ = *due.workloads;
            if (servicePeriod_)
                due.services = take(nextService_, *servicePeriod_);
        }
        if (gpuClients_) {
            due.gpuUsage = take(nextGpuUsage_, gpuUsagePeriod_);
            due.gpuMemory = take(nextGpuMemory_, gpuMemoryPeriod_);
        }
        return due;
    }

  private:
    static Milliseconds gpuUsagePeriod(Milliseconds servicePeriod) {
        return servicePeriod < AttributionCapture::cadence ? Milliseconds{1000} : servicePeriod;
    }
    static Milliseconds gpuMemoryPeriod(Milliseconds servicePeriod) {
        return servicePeriod < AttributionCapture::cadence ? Milliseconds{2000} : servicePeriod;
    }
    static Milliseconds gpuMemoryOffset(Milliseconds servicePeriod) {
        return servicePeriod < AttributionCapture::cadence ? Milliseconds{100} : Milliseconds{};
    }

    SamplingInterval interval_;
    bool workloadsEnabled_, gpuClients_;
    std::optional<Milliseconds> workloadPeriod_, servicePeriod_;
    Milliseconds gpuUsagePeriod_, gpuMemoryPeriod_;
    std::optional<Milliseconds> lastHardware_, lastWorkload_;
    Milliseconds nextHardware_{}, nextWorkload_{}, nextService_{};
    Milliseconds nextGpuUsage_{}, nextGpuMemory_{};
};
} // namespace procglass
