#pragma once
#include "collect/windows/CaptureClock.hpp"
#include "core/HardwareHistory.hpp"

#include <cmath>
#include <cstdint>
#include <optional>

namespace procglass::windows::detail {
// Device-wide counts in consecutive GPU-time windows. The first
// (potentially malformed) record supplies only a boundary to the caller.
struct PmReading {
    std::uint64_t beginNs{}, endNs{};
    double instructions{}, bytes{};
};

class NvidiaPm {
  public:
    // The static program and CUPTI diagnostic retain their reference rates.
    static constexpr double instructionsPerSecond = 10240. * 2'100'000'000.;
    static constexpr double bytesPerSecond = 912'096'000'000.;
    struct Rates {
        double execution, bandwidth;
    };
    static constexpr Rates reference{instructionsPerSecond, bytesPerSecond};
    NvidiaPm(ClockReading anchor, std::uint64_t anchorNs, Rates rates = reference)
        : anchor_(anchor), previous_(anchor), origin_(anchorNs), delivered_(anchorNs), rates_(rates) {}

    [[nodiscard]] std::optional<GpuCounterInterval> accept(ClockReading now, std::uint64_t deliveredNs, PmReading row,
                                                           std::uint64_t measuredNs = 0) {
        // The profiler runs on a different clock from interrupt time. A
        // discontinuity invalidates the session, including any queued rows.
        if (!origin_ || deliveredNs < delivered_ || !remainedAwake(previous_, now) || !remainedAwake(anchor_, now) ||
            std::abs(((now.boot - anchor_.boot) - elapsed(deliveredNs)).count()) > 2) {
            origin_ = 0;
            return {};
        }
        delivered_ = deliveredNs;
        previous_ = now;
        if (row.beginNs < origin_ || row.endNs <= row.beginNs || row.endNs > deliveredNs || row.endNs <= lastEnd_ ||
            !std::isfinite(row.instructions) || row.instructions < 0 || !std::isfinite(row.bytes) || row.bytes < 0)
            return {};
        const auto duration = row.endNs - row.beginNs;
        if (duration < 99'000'000 || duration > 101'000'000)
            return {};
        // Separate decode batches can disagree on a shared edge by a
        // few microseconds. Never extend across missing triggers.
        const auto begin = anchor_.boot + elapsed(row.beginNs);
        const auto end = anchor_.boot + elapsed(row.endNs);
        if (end > now.boot || (lastEnd_ && row.beginNs < lastEnd_ &&
                               (lastEnd_ - row.beginNs > 10'000 || elapsed(row.beginNs) < elapsed(lastEnd_))))
            return {};
        lastEnd_ = row.endNs;
        // Direct triggers provide an exact GPU duration. The calibrated
        // QPC duration above determines placement on the timeline.
        const double seconds = static_cast<double>(measuredNs ? measuredNs : duration) / 1e9;
        if (!(rates_.execution > 0) || !(rates_.bandwidth > 0) || !std::isfinite(rates_.execution) ||
            !std::isfinite(rates_.bandwidth))
            return {};
        const double execution = row.instructions / (rates_.execution * seconds);
        const double bandwidth = row.bytes / (rates_.bandwidth * seconds);
        if (execution > 1 || bandwidth > 1)
            return {};
        return GpuCounterInterval{begin, end, execution, bandwidth};
    }

  private:
    [[nodiscard]] Milliseconds elapsed(std::uint64_t ns) const {
        return Milliseconds{static_cast<Milliseconds::rep>((ns - origin_) / 1'000'000)};
    }
    ClockReading anchor_, previous_;
    std::uint64_t origin_, delivered_, lastEnd_{};
    Rates rates_;
};
} // namespace procglass::windows::detail
