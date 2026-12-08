#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace procglass {
using Milliseconds = std::chrono::milliseconds;
using Microseconds = std::chrono::microseconds;

// Values are interval averages or sample-and-hold readings. Clipping adjusts their time bounds.
template <class Interval> class IntervalRing {
    using Time = decltype(Interval::begin);

  public:
    explicit IntervalRing(std::size_t capacity) : slots_(capacity), identity_(nextIdentity()) {}
    IntervalRing(const IntervalRing& source) {
        *this = source;
    }
    IntervalRing& operator=(const IntervalRing& source) {
        if (this == &source)
            return *this;
        // A published reader owns its slots. Keep an overlapping suffix in the same physical
        // positions, even when either end wraps or the reader misses several publications.
        const bool reuse = canUpdateFrom(source);
        const auto count = reuse ? std::min<std::uint64_t>(source.count_, source.appended_ - appended_) : source.count_;
        if (!reuse) {
            slots_.resize(source.slots_.size());
            identity_ = nextIdentity();
        }
        if (count) {
            const auto start = (source.first_ + source.count_ - count) % slots_.size();
            const auto tail = std::min<std::size_t>(count, slots_.size() - start);
            std::copy_n(source.slots_.begin() + start, tail, slots_.begin() + start);
            std::copy_n(source.slots_.begin(), count - tail, slots_.begin());
        }
        first_ = source.first_;
        count_ = source.count_;
        // Expiration can clip the oldest interval without an append.
        if (count_ > count)
            slots_[first_].begin = source.slots_[first_].begin;
        copiedFrom_ = source.identity_;
        appended_ = source.appended_;
        shortestIncoming_ = source.shortestIncoming_;
        return *this;
    }
    IntervalRing(IntervalRing&& source) noexcept : IntervalRing(0) {
        *this = std::move(source);
    }
    IntervalRing& operator=(IntervalRing&& source) noexcept {
        slots_.swap(source.slots_);
        std::swap(first_, source.first_);
        std::swap(count_, source.count_);
        std::swap(identity_, source.identity_);
        std::swap(copiedFrom_, source.copiedFrom_);
        std::swap(appended_, source.appended_);
        std::swap(shortestIncoming_, source.shortestIncoming_);
        return *this;
    }
    [[nodiscard]] std::uint64_t identity() const {
        return identity_;
    }
    void clear() {
        first_ = count_ = 0;
        appended_ = copiedFrom_ = 0;
        identity_ = nextIdentity();
        shortestIncoming_ = Time::max();
    }
    // Lower bound on the duration of a reading with a predecessor in this capture.
    // Expiration can shorten the first reading, which no longer has a predecessor.
    [[nodiscard]] Time shortestIncomingDuration() const {
        return shortestIncoming_;
    }
    [[nodiscard]] std::size_t capacity() const {
        return slots_.size();
    }
    // The argument must belong to one of this ring's current intervals().
    [[nodiscard]] std::uint64_t serialOf(const Interval& item) const {
        const auto slot = static_cast<std::size_t>(&item - slots_.data());
        const auto offset = slot >= first_ ? slot - first_ : slots_.size() - first_ + slot;
        return appended_ - count_ + 1 + offset;
    }
    [[nodiscard]] bool canUpdateFrom(const IntervalRing& source) const {
        return copiedFrom_ == source.identity_ && slots_.size() == source.slots_.size();
    }
    void ensureCapacity(std::size_t capacity) {
        if (slots_.size() >= capacity)
            return;
        std::vector<Interval> larger(capacity);
        auto dest = larger.begin();
        for (auto part : intervals())
            dest = std::copy(part.begin(), part.end(), dest);
        slots_.swap(larger);
        first_ = 0;
        copiedFrom_ = 0;
    }
    [[nodiscard]] bool append(const Interval& value) {
        if (slots_.empty() || value.begin < Time::zero() || value.end <= value.begin)
            return false;
        const auto next = (first_ + count_) % slots_.size();
        if (count_ && value.begin < slots_[next ? next - 1 : slots_.size() - 1].end)
            return false;
        shortestIncoming_ = count_ ? std::min(shortestIncoming_, value.end - value.begin) : Time::max();
        slots_[next] = value;
        ++appended_;
        copiedFrom_ = 0;
        if (count_ == slots_.size())
            first_ = (first_ + 1) % slots_.size();
        else
            ++count_;
        return true;
    }
    void discardBefore(Time cutoff) {
        if (!count_ || slots_[first_].begin >= cutoff)
            return;
        copiedFrom_ = 0;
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
    [[nodiscard]] auto intervals(Time begin, Time end) const {
        auto parts = intervals();
        for (auto& part : parts) {
            const auto first =
                std::partition_point(part.begin(), part.end(), [&](const auto& i) { return i.end <= begin; });
            const auto past = std::partition_point(first, part.end(), [&](const auto& i) { return i.begin < end; });
            part = {first, past};
        }
        return parts;
    }
    [[nodiscard]] const Interval* at(Time time) const {
        for (auto part : intervals()) {
            auto it =
                std::partition_point(part.begin(), part.end(), [time](const Interval& i) { return i.end <= time; });
            if (it != part.end() && it->begin <= time)
                return &*it;
        }
        return nullptr;
    }

  private:
    static std::uint64_t nextIdentity() {
        static std::atomic_uint64_t next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }
    std::vector<Interval> slots_;
    std::size_t first_{};
    std::size_t count_{};
    std::uint64_t identity_{}, copiedFrom_{}, appended_{};
    Time shortestIncoming_ = Time::max();
};
} // namespace procglass
