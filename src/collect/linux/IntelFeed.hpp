#pragma once
#include "collect/CpuCapture.hpp"
#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/IntelGpu.hpp"
#include <utility>

namespace procglass {
// The workload socket carries GPU reads on the selected hardware cadence.
// Separate observation times keep process scan latency out of GPU history.
class IntelFeed {
  public:
    explicit IntelFeed(std::span<const GpuAdapter> gpus) {
        for (std::size_t i = 0; i < std::min(gpus.size(), GpuPercentages::capacity); ++i)
            if (gpus[i].id == "0000:00:02.0" && gpus[i].monitor != GpuMonitor::standard) {
                memorySlot_ = i;
                if (gpus[i].monitor == GpuMonitor::clock)
                    slot_ = i;
            }
    }
    [[nodiscard]] bool tracksMemory(const TrackingSources& sources) const {
        return memorySlot_ < sources.vram.size() && sources.vram[memorySlot_];
    }
    void retain(const TrackingSources& sources, CpuCapture& capture) {
        if (slot_ < GpuPercentages::capacity && !sources.gpuBusy[slot_])
            reset(capture);
    }
    void reset(CpuCapture& capture) {
        if (active_)
            capture.setTimedGpuActivity(slot_, std::nullopt);
        active_ = false;
        pending_ = false;
        rates_ = {};
    }
    [[nodiscard]] bool active() const {
        return active_;
    }
    [[nodiscard]] std::uint16_t request(const TrackingSources& sources, Milliseconds slot, Milliseconds period) {
        if (slot_ >= GpuPercentages::capacity || !sources.gpuBusy[slot_])
            return 0;
        if (active_ && slot < requested_ + period)
            return collector::keepIntelGpu;
        pending_ = true;
        requested_ = slot;
        period_ = period;
        return collector::intelGpu;
    }

    // Reject a packet outside the request window or in a different time namespace.
    // A remove/re-add while the request was pending also cancels this observation.
    void receive(CpuCapture& capture, const IntelSample& sample, Milliseconds bootOrigin, Milliseconds awakeOrigin,
                 Milliseconds requestedAt, Milliseconds now, Milliseconds awakeNow) {
        if (!std::exchange(pending_, false))
            return;
        const auto boot = Milliseconds{sample.bootNs / 1000000} - bootOrigin;
        const auto awake = Milliseconds{sample.awakeNs / 1000000} - awakeOrigin;
        if (!sample.opened || boot < requestedAt || boot > now || awake < Milliseconds{} || awake > awakeNow ||
            std::abs(((now - boot) - (awakeNow - awake)).count()) > 2) {
            reset(capture);
            return;
        }
        const auto mode = sample.opened & IntelSample::engines ? GpuMonitor::engines : GpuMonitor::clock;
        if (!active_ || mode != mode_) {
            reset(capture);
            capture.setTimedGpuActivity(slot_, mode);
            mode_ = mode;
        }
        const auto current = rates_.observe(sample);
        const auto elapsed = boot - lastBoot_;
        if (active_ && elapsed > Milliseconds{} && elapsed <= 2 * std::max(lastPeriod_, period_) &&
            std::abs((elapsed - (awake - lastAwake_)).count()) <= 2)
            capture.observeGpuActivity(slot_, lastBoot_, boot, last_, current);
        active_ = true;
        last_ = current;
        lastBoot_ = boot;
        lastAwake_ = awake;
        lastPeriod_ = period_;
    }

  private:
    std::size_t slot_{GpuPercentages::capacity}, memorySlot_{GpuPercentages::capacity};
    bool active_{}, pending_{};
    GpuMonitor mode_{};
    Milliseconds requested_{}, period_{}, lastBoot_{}, lastAwake_{}, lastPeriod_{};
    IntelRates rates_;
    GpuActivity last_;
};
} // namespace procglass
