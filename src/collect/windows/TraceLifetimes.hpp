#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace procglass::windows {
// Raw QPC ticks in a single recording. A zero TID denotes a process boundary.
// The PID on a thread event comes from the payload, not the emitting context.
struct TraceBoundary {
    std::int64_t stamp;
    std::uint32_t pid, tid;
    bool start;
    bool rundown{}; // DCStart/DCEnd observe a live ID, not its birth or death.
};
struct TraceLifetime {
    std::int64_t begin, end;
    std::uint32_t pid, tid;
    bool startRundown{}, endRundown{};
    bool operator==(const TraceLifetime&) const = default;
};
struct TraceGap {
    std::int64_t begin, end;
};
enum class TraceFailure {
    none,
    invalidWindow,
    invalidRecord,
    eventOverflow,
    gapOverflow,
    unlocatedLoss,
    clock,
    schema
};

// Single writer during capture. After the consumer drains, finish once before
// querying. All ranges are half-open. A missing start or end stays unresolved.
class TraceLifetimes {
  public:
    static constexpr std::size_t maxEvents = 131072;
    static constexpr std::size_t maxGaps = 256;
    TraceLifetimes();
    TraceLifetimes(const TraceLifetimes&) = delete;
    TraceLifetimes& operator=(const TraceLifetimes&) = delete;

    void reset(std::int64_t begin, std::int64_t end);
    void record(TraceBoundary event);
    void gap(TraceGap interval);
    void invalidate(TraceFailure reason);
    [[nodiscard]] TraceFailure finish();
    [[nodiscard]] TraceFailure failure() const {
        return failure_;
    }
    // Borrowed for synchronous inspection until reset. Never returns partial
    // output from a failed or unfinished recording.
    [[nodiscard]] std::span<const TraceLifetime> lifetimes() const {
        return lifetimes_;
    }
    [[nodiscard]] std::optional<TraceLifetime> processAt(std::uint32_t pid, std::int64_t stamp) const;
    [[nodiscard]] std::optional<TraceLifetime> threadAt(std::uint32_t tid, std::int64_t stamp) const;
    [[nodiscard]] std::optional<TraceLifetime> ownerAt(std::uint32_t tid, std::int64_t stamp) const;

  private:
    [[nodiscard]] std::optional<TraceLifetime> find(std::uint64_t key, std::int64_t stamp) const;
    void mergeGaps();
    std::vector<TraceBoundary> events_;
    std::vector<TraceGap> gaps_;
    std::vector<TraceLifetime> lifetimes_;
    std::int64_t begin_{}, end_{};
    TraceFailure failure_{TraceFailure::invalidWindow};
    bool finished_{};
};
} // namespace procglass::windows
