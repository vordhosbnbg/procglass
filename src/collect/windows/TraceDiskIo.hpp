#pragma once
#include "collect/windows/TraceLifetimes.hpp"

namespace procglass::windows {
// Classic DiskIo read/write events, with raw QPC ticks. The IRP is only a
// transient correlation value. Never export it or treat it as a stable ID.
struct DiskEvent {
    std::int64_t stamp{};
    std::uint64_t request{}, offset{};
    std::uint32_t tid{}, disk{}, bytes{};
    bool write{}, start{};
};
enum class DiskJoin { missingStart, conflict, unknownThread, unknownOwner, attributed };
struct DiskTransfer {
    std::int64_t issued{}, completed{}, processStart{};
    std::uint64_t offset{};
    std::uint32_t disk{}, bytes{}, tid{}, pid{};
    bool write{};
    DiskJoin join{};
    // With DCStart, processStart is a session-local observation, never a creation time.
    bool processStartRundown{}, usedRundown{};
};

// One bounded capture including its lifetime evidence. A failed capture
// returns no transfers. Unmatched completions still count towards disk totals.
class TraceDiskIo {
  public:
    static constexpr std::size_t maxEvents = 65536;
    TraceDiskIo();
    // Optional stop-time enumeration can arrive after the disk window.
    void reset(std::int64_t from, std::int64_t until, std::optional<std::int64_t> lifetimeUntil = {});
    void record(TraceBoundary boundary) {
        lifetimes_.record(boundary);
    }
    void disk(DiskEvent event);
    void invalidate(TraceFailure reason);
    [[nodiscard]] TraceFailure finish();
    [[nodiscard]] const TraceLifetimes& lifetimes() const {
        return lifetimes_;
    }
    [[nodiscard]] std::span<const DiskTransfer> transfers() const {
        return transfers_;
    }

  private:
    TraceLifetimes lifetimes_;
    std::vector<DiskEvent> events_;
    std::vector<DiskTransfer> transfers_;
    std::int64_t from_{}, until_{};
    bool finished_{};
};
} // namespace procglass::windows
