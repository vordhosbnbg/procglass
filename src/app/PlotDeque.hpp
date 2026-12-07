#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <span>
#include <vector>

namespace procglass {
template <class T> struct PlotParts {
    std::array<std::span<const T>, 2> parts;
    [[nodiscard]] std::size_t size() const {
        return parts[0].size() + parts[1].size();
    }
    [[nodiscard]] bool empty() const {
        return !size();
    }
    [[nodiscard]] const T& operator[](std::size_t i) const {
        return i < parts[0].size() ? parts[0][i] : parts[1][i - parts[0].size()];
    }
};

// Chart spans and rolling extrema need both ends. Grow only to the source ring's record limit.
template <class T> class PlotDeque {
  public:
    [[nodiscard]] PlotParts<T> view() const {
        const std::span<const T> data(slots_);
        const auto first = std::min(count_, slots_.size() - head_);
        return {{data.subspan(head_, first), data.first(count_ - first)}};
    }
    [[nodiscard]] bool empty() const {
        return !count_;
    }
    T& front() {
        return slots_[head_];
    }
    T& back() {
        return slots_[index(count_ - 1)];
    }
    void clear() {
        head_ = count_ = 0;
    }
    void popFront() {
        head_ = index(1);
        --count_;
    }
    void popBack() {
        --count_;
    }
    void pushBack(T item, std::size_t limit) {
        makeRoom(limit);
        slots_[index(count_++)] = item;
    }
    void pushFront(T item, std::size_t limit) {
        makeRoom(limit);
        head_ = head_ ? head_ - 1 : slots_.size() - 1;
        slots_[head_] = item;
        ++count_;
    }

  private:
    std::size_t index(std::size_t offset) const {
        auto slot = head_ + offset;
        return slot < slots_.size() ? slot : slot - slots_.size();
    }
    void makeRoom(std::size_t limit) {
        if (count_ < slots_.size())
            return;
        assert(count_ < limit);
        std::vector<T> larger(std::min(limit, std::max<std::size_t>(16, count_ * 2)));
        auto out = larger.begin();
        for (auto part : view().parts)
            out = std::copy(part.begin(), part.end(), out);
        slots_.swap(larger);
        head_ = 0;
    }

    std::vector<T> slots_;
    std::size_t head_{}, count_{};
};
} // namespace procglass
