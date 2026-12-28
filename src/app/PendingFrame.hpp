#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>

namespace procglass {
enum FrameCause : unsigned {
    hardwareChange = 1,
    workloadChange = 2,
    animationTick = 4,
    pointerInput = 8,
    otherInput = 16,
    windowChange = 32
};

class PendingFrame {
  public:
    unsigned causes{};

    // Give the outstanding reply a short head start on the next draw. An input
    // event or another publication can release it before the deadline.
    std::int64_t readyAt(std::int64_t nowUs, std::int64_t displayUs, bool awaitWorkload) {
        if (causes != hardwareChange || !awaitWorkload)
            return displayUs;
        if (!replyDeadlineUs_)
            replyDeadlineUs_ = nowUs + 10'000;
        return std::max(displayUs, replyDeadlineUs_);
    }

    unsigned take() {
        return std::exchange(*this, {}).causes;
    }

  private:
    std::int64_t replyDeadlineUs_{};
};
} // namespace procglass
