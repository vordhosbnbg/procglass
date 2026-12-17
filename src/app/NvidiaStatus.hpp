#pragma once

#include "collect/windows/NvidiaIssue.hpp"

namespace procglass {
constexpr const char* nvidiaStatusText(windows::NvidiaIssue issue) {
    using enum windows::NvidiaIssue;
    switch (issue) {
    case none:
        return "Waiting for a complete counter interval";
    case selectAdapter:
        return "Select one NVIDIA GPU chart";
    case adapterUnavailable:
        return "Selected GPU unavailable or unsupported";
    case profileRejected:
        return "Counter profile failed validation";
    case accessDenied:
        return "NVIDIA denied counter access";
    case inUse:
        return "Another profiler is using the counters";
    case startupFailed:
        return "Counter startup failed";
    case interrupted:
        return "Counter sampling stopped";
    case elevationCancelled:
        return "Administrator approval cancelled";
    case elevationFailed:
        return "Could not start the elevated sampler";
    case helperStopped:
        return "Elevated sampler stopped";
    case taskFailed:
        return "Scheduled sampler unavailable";
    }
    return "Counters unavailable";
}

inline constexpr char nvidiaAccessHelp[] =
    "Check GPU counter permissions in the NVIDIA App under System > Advanced > Developer.";
} // namespace procglass
