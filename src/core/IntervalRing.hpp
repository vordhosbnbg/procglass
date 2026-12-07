#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <span>
#include <vector>

namespace procglass {
using Milliseconds = std::chrono::milliseconds;

// Values are interval averages or sample-and-hold readings. Clipping adjusts their time bounds.
template <class Interval> class IntervalRing {
  public:
    explicit IntervalRing(std::size_t capacity) : slots_(capacity) {}
    void ensureCapacity(std::size_t capacity) {
        if (slots_.size() >= capacity)
            return;
        std::vector<Interval> larger(capacity);
        auto dest = larger.begin();
        for (auto part : intervals())
            dest = std::copy(part.begin(), part.end(), dest);
        slots_.swap(larger);
        first_ = 0;
    }
    [[nodiscard]] bool append(const Interval& value) {
        if (slots_.empty() || value.begin < Milliseconds::zero() || value.end <= value.begin)
            return false;
        const auto next = (first_ + count_) % slots_.size();
        if (count_ && value.begin < slots_[next ? next - 1 : slots_.size() - 1].end)
            return false;
        slots_[next] = value;
        if (count_ == slots_.size())
            first_ = (first_ + 1) % slots_.size();
        else
            ++count_;
        return true;
    }
    void discardBefore(Milliseconds cutoff) {
        while (count_ && slots_[first_].end <= cutoff) {
            first_ = (first_ + 1) % slots_.size();
            --count_;
        }
        if (count_)
            slots_[first_].begin = std::max(slots_[first_].begin, cutoff);
    }
    [[nodiscard]] std::array<std::span<const Interval>, 2> intervals() const {
        const std::span<const Interval> slots(slots_);
        const auto tail = std::min(count_, slots.size() - first_);
        return {slots.subspan(first_, tail), slots.first(count_ - tail)};
    }
    [[nodiscard]] const Interval* at(Milliseconds time) const {
        for (auto part : intervals()) {
            auto it =
                std::partition_point(part.begin(), part.end(), [time](const Interval& i) { return i.end <= time; });
            if (it != part.end() && it->begin <= time)
                return &*it;
        }
        return nullptr;
    }

  private:
    std::vector<Interval> slots_;
    std::size_t first_{};
    std::size_t count_{};
};
} // namespace procglass
