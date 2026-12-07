#pragma once
#include "app/PlotDeque.hpp"
#include "core/IntervalRing.hpp"
#include <cstdint>

namespace procglass {
struct PlotSpan {
    Milliseconds begin, end;
    double peak;
};

// Each instance supplies one fill and two independent strokes. Capture times wrap
// modulo 2^32. The vertex shader subtracts the visible origin before converting to float.
struct ChartInstance {
    std::uint32_t begin, end;
    float value, previous;
    bool operator==(const ChartInstance&) const = default;
};
inline ChartInstance chartInstance(PlotParts<PlotSpan> parts, std::size_t n) {
    const auto& span = parts[n];
    const float prior = n && parts[n - 1].end == span.begin ? static_cast<float>(parts[n - 1].peak) : -1.f;
    return {static_cast<std::uint32_t>(span.begin.count()), static_cast<std::uint32_t>(span.end.count()),
            static_cast<float>(span.peak), prior};
}

// Logical slot numbers stay stable when either edge moves or the CPU deque grows.
// The interior [cleanBegin, cleanEnd) already has the correct span and incoming join on the GPU.
class ChartSpans {
  public:
    using Slot = std::int64_t;
    struct Range {
        Slot begin, end;
    };
    [[nodiscard]] PlotParts<PlotSpan> view() const {
        return spans_.view();
    }
    [[nodiscard]] bool empty() const {
        return spans_.empty();
    }
    [[nodiscard]] const PlotSpan& front() const {
        return view()[0];
    }
    [[nodiscard]] const PlotSpan& back() const {
        auto parts = view();
        return parts[parts.size() - 1];
    }
    [[nodiscard]] Range range() const {
        return {first_, first_ + static_cast<Slot>(view().size())};
    }
    [[nodiscard]] std::array<Range, 2> changes(std::uint64_t owner) const {
        auto [begin, end] = range();
        if (!owner || owner_ != owner || cleanBegin_ >= cleanEnd_)
            return {{{begin, end}, {end, end}}};
        return {{{begin, cleanBegin_}, {cleanEnd_, end}}};
    }
    void uploaded(std::uint64_t owner) {
        owner_ = owner;
        const auto all = range();
        cleanBegin_ = all.begin;
        cleanEnd_ = all.end;
    }
    void clear() {
        spans_.clear();
        first_ = cleanBegin_ = cleanEnd_ = 0;
    }
    void popFront() {
        spans_.popFront();
        cleanBegin_ = std::max(cleanBegin_, ++first_);
    }
    void popBack() {
        spans_.popBack();
        cleanEnd_ = std::min(cleanEnd_, range().end);
    }
    void pushBack(PlotSpan span, std::size_t limit) {
        spans_.pushBack(span, limit);
    }
    void pushFront(PlotSpan span, std::size_t limit) {
        spans_.pushFront(span, limit);
        --first_;
        // The old first span now has a different predecessor.
        cleanBegin_ = std::max(cleanBegin_, first_ + 2);
    }
    void setBegin(Milliseconds time) {
        if (front().begin != time) {
            spans_.front().begin = time;
            cleanBegin_ = std::max(cleanBegin_, first_ + 1);
        }
    }
    void setEnd(Milliseconds time) {
        if (back().end != time) {
            spans_.back().end = time;
            cleanEnd_ = std::min(cleanEnd_, range().end - 1);
        }
    }

  private:
    PlotDeque<PlotSpan> spans_;
    Slot first_{}, cleanBegin_{}, cleanEnd_{};
    std::uint64_t owner_{};
};
} // namespace procglass
