#pragma once
#include "collect/linux/AttributionCapture.hpp"
#include "collect/linux/HardwareSampler.hpp"

namespace procglass {
class WorkloadReplay {
  public:
    static constexpr unsigned jobs = 20;
    WorkloadReplay();
    void observe(Milliseconds time, std::uint64_t machineBusyTicks, const HardwareReading& hardware);
    [[nodiscard]] const WorkloadHistory& history() const {
        return capture_.history();
    }

  private:
    AttributionCapture capture_{10000};
    std::array<ProcessObservation, 1 + 3 * jobs> tasks_;
    std::array<CgroupObservation, 1 + jobs> groups_;
    Milliseconds last_{-1};
    std::uint64_t previousTicks_{};
    ProcessIo previousIo_{};
};
} // namespace procglass
