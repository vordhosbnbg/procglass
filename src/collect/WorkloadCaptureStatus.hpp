#pragma once

#include <cstdint>

namespace procglass {
enum class WorkloadCaptureMode : std::uint8_t { off, replay, procfs, fallback, bpf, scheduler, waiting, windows };
enum class CollectorIssue : std::uint8_t {
    none,
    missingSocket,
    accessDenied,
    inactiveSocket,
    rejectedSnapshot,
    timedOut,
    incompatibleReply,
    disconnected,
    systemError,
};

struct WorkloadCaptureStatus {
    WorkloadCaptureMode mode{};
    CollectorIssue issue{};
    std::uint16_t processIntervalMs{};
    int systemError{};
    bool operator==(const WorkloadCaptureStatus&) const = default;
};
} // namespace procglass
