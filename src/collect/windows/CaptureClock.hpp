#pragma once
#include "core/CpuHistory.hpp"

namespace procglass::windows {
struct ClockReading {
    Milliseconds boot, awake;
};
[[nodiscard]] bool remainedAwake(ClockReading begin, ClockReading end);
class CaptureClock {
  public:
    struct Origin {
        std::uint64_t boot, awake;
    };
    CaptureClock();
    [[nodiscard]] Origin origin() const {
        return origin_;
    }
    // Both processes read the same system clocks in 100 ns units.
    [[nodiscard]] bool alignTo(Origin origin);
    [[nodiscard]] ClockReading now() const;

  private:
    Origin origin_{};
};
} // namespace procglass::windows
