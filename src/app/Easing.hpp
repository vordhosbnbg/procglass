#pragma once
#include <algorithm>
#include <cmath>

namespace procglass {
// A short ease-out in monotonic seconds. A new gesture starts at the currently displayed state.
inline double easedProgress(double start, double now) {
    constexpr double duration = .16;
    const auto remaining = 1.0 - std::clamp((now - start) / duration, 0.0, 1.0);
    return 1.0 - remaining * remaining * remaining;
}

class EasedValue {
  public:
    explicit EasedValue(double initial = 0) : start_(initial), target_(initial), value_(initial) {}
    void snap(double value) {
        start_ = target_ = value_ = value;
    }
    double approach(double target, double now, bool animate) {
        if (!animate) {
            snap(target);
        } else {
            if (target != target_) {
                start_ = value_;
                target_ = target;
                since_ = now;
            }
            if (moving())
                value_ = std::lerp(start_, target_, easedProgress(since_, now));
        }
        return value_;
    }
    [[nodiscard]] bool moving() const {
        return value_ != target_;
    }
    [[nodiscard]] double value() const {
        return value_;
    }

  private:
    double start_, target_, value_;
    double since_{};
};
} // namespace procglass
