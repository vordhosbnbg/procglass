#pragma once
#include "collect/windows/CaptureClock.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass::windows::detail {
// NVML sample timestamps are UTC microseconds. Convert them with one fixed
// origin until the wall and capture clocks separate, then start a new run.
class BusySamples {
  public:
    static constexpr unsigned limit = 128; // up to 10 seconds at the fastest supported hardware period
    void reset() {
        origin_ = cursor_ = last_ = spacing_ = 0;
        count_ = 0;
    }
    void start(ClockReading now, std::uint64_t utc) {
        count_ = 0;
        const auto elapsed = std::chrono::duration_cast<Microseconds>(now.boot).count();
        if (utc <= static_cast<std::uint64_t>(elapsed)) {
            reset();
            return;
        }
        const auto origin = utc - elapsed;
        if (!origin_ || !remainedAwake(previous_, now) || previous_.boot + Milliseconds{12000} < now.boot ||
            origin > origin_ + 4000 || origin + 4000 < origin_) {
            origin_ = origin;
            cursor_ = utc;
            last_ = 0;
            spacing_ = 0;
        }
        previous_ = now;
    }
    [[nodiscard]] std::uint64_t cursor() const {
        return cursor_;
    }
    void accept(std::uint64_t stamp, unsigned percent, std::uint64_t utc) {
        if (!origin_ || stamp <= cursor_)
            return;
        if (stamp > utc || percent > 100) {
            cursor_ = std::min(stamp, utc);
            last_ = 0;
            return;
        }
        cursor_ = stamp;
        const auto older = std::exchange(last_, stamp);
        if (!older)
            return;
        const auto span = stamp - older;
        // A second record only microseconds later is not a new busy window.
        // Missing timestamps break continuity instead of stretching activity.
        if (span < 100000 || span > 1200000)
            return;
        if (spacing_ && (span * 2 > spacing_ * 3 || span * 3 < spacing_ * 2)) {
            spacing_ = 0;
            return;
        }
        spacing_ = span;
        if (count_ == readings_.size())
            return;
        const auto time = [&](std::uint64_t t) {
            return Milliseconds{static_cast<Milliseconds::rep>((t - origin_) / 1000)};
        };
        const float fraction = percent / 100.f;
        readings_[count_++] = {time(older), time(stamp), fraction, fraction};
    }
    [[nodiscard]] std::span<const GaugeInterval> readings(Milliseconds from = {}) const {
        auto data = std::span(readings_).first(count_);
        while (!data.empty() && data.front().begin < from)
            data = data.subspan(1);
        return data;
    }

  private:
    ClockReading previous_{};
    std::uint64_t origin_{}, cursor_{}, last_{}, spacing_{};
    std::array<GaugeInterval, limit> readings_{};
    unsigned count_{};
};
} // namespace procglass::windows::detail
