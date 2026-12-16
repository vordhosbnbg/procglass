#pragma once
#include "collect/windows/CaptureClock.hpp"
#include "core/HardwareHistory.hpp"
#include <optional>

namespace procglass::windows::detail {
// NVML sample timestamps are UTC microseconds. Convert them with one fixed
// origin until the wall and capture clocks separate, then start a new run.
class BusySamples {
  public:
    static constexpr unsigned limit = 128; // up to 10 seconds at the fastest supported hardware period
    void reset() {
        origin_ = cursor_ = last_ = spacing_ = 0;
        pending_.reset();
        count_ = 0;
    }
    void start(ClockReading now, std::uint64_t utc) {
        count_ = 0;
        const auto origin = clockOrigin(now, utc);
        if (!origin) {
            reset();
            return;
        }
        if (!continuous(now, origin)) {
            reset();
            origin_ = origin;
            cursor_ = utc;
        } else if (pending_ && pending_->end <= now.boot) {
            readings_[count_++] = *pending_;
            pending_.reset();
        }
        previous_ = now;
    }
    // A fixed UTC origin can put a valid driver time just beyond the
    // millisecond capture clock. Keep the original bounds for the next poll.
    void finish(ClockReading now, std::uint64_t utc) {
        if (!continuous(now, clockOrigin(now, utc))) {
            reset();
            return;
        }
        // Valid samples are at least 100 ms apart. At most one can be
        // inside the 4 ms clock tolerance at the end of the batch.
        if (count_ && readings_[count_ - 1].end > now.boot)
            pending_ = readings_[--count_];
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
    static std::uint64_t clockOrigin(ClockReading now, std::uint64_t utc) {
        const auto elapsed = static_cast<std::uint64_t>(std::chrono::duration_cast<Microseconds>(now.boot).count());
        return utc > elapsed ? utc - elapsed : 0;
    }
    bool continuous(ClockReading now, std::uint64_t origin) const {
        return origin_ && origin && remainedAwake(previous_, now) && now.boot - previous_.boot <= Milliseconds{12000} &&
               (origin > origin_ ? origin - origin_ : origin_ - origin) <= 4000;
    }

    ClockReading previous_{};
    std::uint64_t origin_{}, cursor_{}, last_{}, spacing_{};
    std::optional<GaugeInterval> pending_;
    std::array<GaugeInterval, limit + 1> readings_{}; // one deferred interval plus a full batch
    unsigned count_{};
};
} // namespace procglass::windows::detail
