#pragma once
#include "collect/windows/CpuSampler.hpp"

#include <string_view>

namespace procglass::windows::detail {
[[nodiscard]] std::optional<unsigned> cpuPosition(std::wstring_view name);

// A disappearing or reset timer can be masked by a larger increase on another CPU.
// Check the full set even for callers that request only the aggregate.
class CpuContinuity {
  public:
    [[nodiscard]] bool accept(CpuSource source, unsigned online, const LogicalCpuCounters& readings);
    [[nodiscard]] CpuSource source() const {
        return source_;
    }

  private:
    CpuSource source_{CpuSource::unavailable};
    unsigned online_{};
    LogicalCpuCounters previous_;
};
} // namespace procglass::windows::detail
