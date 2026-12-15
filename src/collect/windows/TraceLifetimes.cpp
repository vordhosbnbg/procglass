#include "collect/windows/TraceLifetimes.hpp"

#include <algorithm>
#include <utility>

namespace procglass::windows {
namespace {
// A TID is global across processes. Sorting threads by (PID, TID) would
// conceal overlapping claims on a reused TID from different processes.
constexpr std::uint64_t threadKey(std::uint32_t tid) {
    return (std::uint64_t{1} << 32) | tid;
}
constexpr std::uint64_t keyOf(const auto& record) {
    return record.tid ? threadKey(record.tid) : record.pid;
}
} // namespace

TraceLifetimes::TraceLifetimes() {
    events_.reserve(maxEvents);
    gaps_.reserve(maxGaps);
    lifetimes_.reserve(maxEvents / 2);
}

void TraceLifetimes::reset(std::int64_t begin, std::int64_t end) {
    begin_ = begin;
    end_ = end;
    events_.clear();
    gaps_.clear();
    lifetimes_.clear();
    failure_ = begin < end ? TraceFailure::none : TraceFailure::invalidWindow;
    finished_ = false;
}

void TraceLifetimes::invalidate(TraceFailure reason) {
    if (failure_ == TraceFailure::none && reason != TraceFailure::none) {
        failure_ = reason;
        lifetimes_.clear();
    }
}

void TraceLifetimes::record(TraceBoundary event) {
    if (finished_ || failure_ != TraceFailure::none || event.stamp < begin_ || event.stamp >= end_)
        return;
    if (!event.pid)
        invalidate(TraceFailure::invalidRecord);
    else if (events_.size() == maxEvents)
        invalidate(TraceFailure::eventOverflow);
    else
        events_.push_back(event);
}

void TraceLifetimes::gap(TraceGap interval) {
    if (finished_ || failure_ != TraceFailure::none)
        return;
    if (interval.begin >= interval.end) {
        invalidate(TraceFailure::unlocatedLoss);
        return;
    }
    interval.begin = std::max(interval.begin, begin_);
    interval.end = std::min(interval.end, end_);
    if (interval.begin >= interval.end)
        return;
    if (gaps_.size() == maxGaps)
        invalidate(TraceFailure::gapOverflow);
    else
        gaps_.push_back(interval);
}

void TraceLifetimes::mergeGaps() {
    std::sort(gaps_.begin(), gaps_.end(), [](TraceGap a, TraceGap b) { return a.begin < b.begin; });
    std::size_t used{};
    for (auto gap : gaps_) {
        if (used && gaps_[used - 1].end >= gap.begin)
            gaps_[used - 1].end = std::max(gaps_[used - 1].end, gap.end);
        else
            gaps_[used++] = gap;
    }
    gaps_.resize(used);
}

TraceFailure TraceLifetimes::finish() {
    if (finished_ || failure_ != TraceFailure::none)
        return failure_;
    finished_ = true;
    mergeGaps();
    std::sort(events_.begin(), events_.end(),
              [](const auto& a, const auto& b) { return std::pair{keyOf(a), a.stamp} < std::pair{keyOf(b), b.stamp}; });

    const TraceBoundary* open = nullptr;
    bool ambiguous = false;
    std::uint64_t previousKey{};
    std::size_t previousSegment{};
    for (std::size_t i = 0; i < events_.size();) {
        const auto& event = events_[i];
        const auto key = keyOf(event);
        auto next = i + 1;
        while (next < events_.size() && keyOf(events_[next]) == key && events_[next].stamp == event.stamp)
            ++next;
        const bool tied = next != i + 1;
        i = next;
        const auto gap = std::upper_bound(gaps_.begin(), gaps_.end(), event.stamp,
                                          [](auto stamp, TraceGap g) { return stamp < g.end; });
        if (gap != gaps_.end() && gap->begin <= event.stamp)
            continue;
        const auto segment = static_cast<std::size_t>(gap - gaps_.begin());
        if (previousKey != key || previousSegment != segment) {
            open = nullptr;
            ambiguous = false;
        }
        previousKey = key;
        previousSegment = segment;

        // Never order simultaneous claims by callback order. A conflicting
        // start also poisons the pair until an end or a gap clears it.
        if (tied) {
            open = nullptr;
            ambiguous = true;
        } else if (event.start) {
            ambiguous = ambiguous || open != nullptr;
            open = &event;
        } else {
            if (open && !ambiguous && open->pid == event.pid)
                lifetimes_.push_back({open->stamp, event.stamp, event.pid, event.tid, open->rundown, event.rundown});
            open = nullptr;
            ambiguous = false;
        }
    }
    return failure_;
}

std::optional<TraceLifetime> TraceLifetimes::find(std::uint64_t key, std::int64_t stamp) const {
    auto it =
        std::upper_bound(lifetimes_.begin(), lifetimes_.end(), std::pair{key, stamp},
                         [](auto needle, const auto& span) { return needle < std::pair{keyOf(span), span.begin}; });
    if (it == lifetimes_.begin())
        return {};
    --it;
    if (keyOf(*it) != key || stamp >= it->end)
        return {};
    return *it;
}

std::optional<TraceLifetime> TraceLifetimes::processAt(std::uint32_t pid, std::int64_t stamp) const {
    return find(pid, stamp);
}

std::optional<TraceLifetime> TraceLifetimes::threadAt(std::uint32_t tid, std::int64_t stamp) const {
    return find(threadKey(tid), stamp);
}

std::optional<TraceLifetime> TraceLifetimes::ownerAt(std::uint32_t tid, std::int64_t stamp) const {
    const auto thread = threadAt(tid, stamp);
    if (!thread)
        return {};
    // Rundown enumerates processes and threads separately. Only their observed
    // intersection is evidence. A real birth or exit still constrains the
    // entire matching edge of the thread, even across a reused PID.
    const auto process = processAt(thread->pid, stamp);
    if (!process || (thread->begin < process->begin && !(thread->startRundown && process->startRundown)) ||
        (thread->end > process->end && !(thread->endRundown && process->endRundown)))
        return {};
    return process;
}
} // namespace procglass::windows
