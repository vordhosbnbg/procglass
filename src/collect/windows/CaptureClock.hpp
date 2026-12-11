#pragma once
#include "core/CpuHistory.hpp"

namespace procglass::windows {
struct ClockReading {
    Milliseconds boot, awake;
};
[[nodiscard]] bool remainedAwake(ClockReading begin, ClockReading end);
class CaptureClock {
  public:
    CaptureClock();
    [[nodiscard]] ClockReading now() const;

  private:
    std::uint64_t bootOrigin_{}, awakeOrigin_{};
};
} // namespace procglass::windows
