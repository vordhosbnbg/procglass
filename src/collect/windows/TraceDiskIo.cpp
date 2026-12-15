#include "collect/windows/TraceDiskIo.hpp"

#include <algorithm>
#include <limits>
#include <tuple>

namespace procglass::windows {
namespace {
constexpr auto unknown = std::numeric_limits<std::uint32_t>::max();
static_assert(TraceDiskIo::maxEvents * (sizeof(DiskEvent) + sizeof(DiskTransfer)) +
                  TraceLifetimes::maxEvents * (sizeof(TraceBoundary) + sizeof(TraceLifetime) / 2) +
                  TraceLifetimes::maxGaps * sizeof(TraceGap) <=
              16 * 1024 * 1024);

void attribute(DiskTransfer& transfer, const DiskEvent& start, const TraceLifetimes& lifetimes) {
    if (transfer.write != start.write) {
        transfer.join = DiskJoin::conflict;
        return;
    }
    transfer.issued = start.stamp;
    if (!start.tid || start.tid == unknown || !transfer.tid || transfer.tid == unknown) {
        transfer.join = DiskJoin::unknownThread;
        return;
    }
    if (start.tid != transfer.tid) {
        transfer.join = DiskJoin::conflict;
        return;
    }
    // Completion may occur after the issuer exits and the TID is recycled.
    const auto owner = lifetimes.ownerAt(start.tid, start.stamp);
    if (!owner) {
        transfer.join = DiskJoin::unknownOwner;
        return;
    }
    transfer.pid = owner->pid;
    transfer.processStart = owner->begin;
    transfer.processStartRundown = owner->startRundown;
    const auto thread = lifetimes.threadAt(start.tid, start.stamp);
    transfer.usedRundown = owner->startRundown || owner->endRundown || thread->startRundown || thread->endRundown;
    transfer.join = DiskJoin::attributed;
}
} // namespace

TraceDiskIo::TraceDiskIo() {
    events_.reserve(maxEvents);
    transfers_.reserve(maxEvents);
}
void TraceDiskIo::reset(std::int64_t from, std::int64_t until, std::optional<std::int64_t> lifetimeUntil) {
    from_ = from;
    until_ = until;
    lifetimes_.reset(from, lifetimeUntil.value_or(until));
    if (from >= until || lifetimeUntil.value_or(until) < until)
        lifetimes_.invalidate(TraceFailure::invalidWindow);
    events_.clear();
    transfers_.clear();
    finished_ = false;
}
void TraceDiskIo::invalidate(TraceFailure reason) {
    if (reason != TraceFailure::none) {
        lifetimes_.invalidate(reason);
        transfers_.clear();
    }
}
void TraceDiskIo::disk(DiskEvent event) {
    if (finished_ || lifetimes_.failure() != TraceFailure::none || event.stamp < from_ || event.stamp >= until_)
        return;
    if (events_.size() == maxEvents)
        invalidate(TraceFailure::eventOverflow);
    else if (!event.start &&
             (event.disk == unknown || event.offset > std::numeric_limits<std::uint64_t>::max() - event.bytes))
        invalidate(TraceFailure::invalidRecord);
    else
        events_.push_back(event);
}
TraceFailure TraceDiskIo::finish() {
    if (finished_ || lifetimes_.finish() != TraceFailure::none)
        return lifetimes_.failure();
    finished_ = true;
    std::sort(events_.begin(), events_.end(),
              [](const auto& a, const auto& b) { return std::tie(a.request, a.stamp) < std::tie(b.request, b.stamp); });
    const DiskEvent* open{};
    bool conflict{};
    for (std::size_t i = 0; i < events_.size();) {
        const auto& event = events_[i];
        if (!i || event.request != events_[i - 1].request) {
            open = nullptr;
            conflict = false;
        }
        auto next = i + 1;
        while (next < events_.size() && events_[next].request == event.request && events_[next].stamp == event.stamp)
            ++next;
        // Tied timestamps cannot establish the order of IRP reuse. Keep all
        // physical completions, but do not guess which request they finished.
        const bool tied = next != i + 1;
        if (tied) {
            open = nullptr;
            conflict = true;
        }
        for (; i < next; ++i) {
            const auto& record = events_[i];
            if (record.start) {
                conflict = conflict || open != nullptr;
                open = &record;
                continue;
            }
            DiskTransfer transfer{0,
                                  record.stamp,
                                  0,
                                  record.offset,
                                  record.disk,
                                  record.bytes,
                                  record.tid,
                                  0,
                                  record.write,
                                  DiskJoin::missingStart};
            if (conflict || tied)
                transfer.join = DiskJoin::conflict;
            else if (record.request && open)
                attribute(transfer, *open, lifetimes_);
            transfers_.push_back(transfer);
            open = nullptr;
            conflict = tied;
        }
    }
    events_.clear();
    std::sort(transfers_.begin(), transfers_.end(),
              [](const auto& a, const auto& b) { return a.completed < b.completed; });
    return TraceFailure::none;
}
} // namespace procglass::windows
