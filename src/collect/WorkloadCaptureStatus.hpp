#pragma once

#ifdef PROCGLASS_WINDOWS_NVIDIA
#include "collect/windows/NvidiaIssue.hpp"
#endif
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
#ifdef PROCGLASS_WINDOWS_NVIDIA
    windows::NvidiaIssue nvidiaIssue{};
#ifdef PROCGLASS_WINDOWS_SAMPLER
    bool nvidiaHelper{};
    bool nvidiaScheduled{};
    windows::NvidiaTask nvidiaTask{};
    windows::NvidiaTaskResult nvidiaTaskResult{};
#endif
#endif
    bool operator==(const WorkloadCaptureStatus&) const = default;
};
} // namespace procglass
