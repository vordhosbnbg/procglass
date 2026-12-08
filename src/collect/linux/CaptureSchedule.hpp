#pragma once
#include "collect/linux/AttributionCapture.hpp"
#include "core/SamplingInterval.hpp"

namespace procglass {
struct SamplesDue {
    std::optional<Milliseconds> hardware, workloads, services;
};

// Deadlines use elapsed capture time. A late wake takes one reading per due source.
class CaptureSchedule {
  public:
    explicit CaptureSchedule(bool workloads, Milliseconds period = AttributionCapture::cadence,
                             Milliseconds servicePeriod = AttributionCapture::cadence)
        : workloadsEnabled_(workloads), workloadPeriod_(period), servicePeriod_(servicePeriod) {}
    void setInterval(SamplingInterval interval, Milliseconds now) {
        if (interval != interval_) {
            interval_ = interval;
            if (lastHardware_)
                nextHardware_ = std::max(now, *lastHardware_ + interval.duration());
        }
    }
    [[nodiscard]] Milliseconds nextDeadline() const {
        return workloadsEnabled_ ? std::min({nextHardware_, nextWorkload_, nextService_}) : nextHardware_;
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
            due.workloads = take(nextWorkload_, workloadPeriod_);
            due.services = take(nextService_, servicePeriod_);
        }
        return due;
    }

  private:
    SamplingInterval interval_;
    bool workloadsEnabled_;
    Milliseconds workloadPeriod_, servicePeriod_;
    std::optional<Milliseconds> lastHardware_;
    Milliseconds nextHardware_{}, nextWorkload_{}, nextService_{};
};
} // namespace procglass
