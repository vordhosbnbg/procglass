#pragma once

#include <algorithm>
#include <chrono>

namespace procglass {
class SamplingInterval {
  public:
    static constexpr int firstStep = 1, lastStep = 19;
    constexpr SamplingInterval() = default;
    explicit constexpr SamplingInterval(int step) : step_(std::clamp(step, firstStep, lastStep)) {}
    [[nodiscard]] constexpr int step() const {
        return step_;
    }
    [[nodiscard]] constexpr std::chrono::milliseconds duration() const {
        return std::chrono::milliseconds{step_ <= 10 ? step_ * 100 : (step_ - 9) * 1000};
    }
    bool operator==(const SamplingInterval&) const = default;

  private:
    int step_{firstStep};
};
} // namespace procglass
