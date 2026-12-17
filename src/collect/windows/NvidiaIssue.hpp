#pragma once

#include <cstdint>

namespace procglass::windows {
enum class NvidiaTask : std::uint8_t { unavailable, missing, ready, invalid, configuring };
enum class NvidiaTaskAction : std::uint8_t { none, install, remove };
enum class NvidiaTaskResult : std::uint8_t { none, cancelled, failed };
// A session can be waiting for its first interval without reporting an issue.
// Only published counter history establishes that the readings are active.
enum class NvidiaIssue : std::uint8_t {
    none,
    selectAdapter,
    adapterUnavailable,
    profileRejected,
    accessDenied,
    inUse,
    startupFailed,
    interrupted,
    elevationCancelled,
    elevationFailed,
    helperStopped,
    taskFailed,
};
constexpr bool canRequestElevation(NvidiaIssue issue) {
    return issue == NvidiaIssue::accessDenied || issue == NvidiaIssue::elevationCancelled ||
           issue == NvidiaIssue::elevationFailed || issue == NvidiaIssue::helperStopped ||
           issue == NvidiaIssue::taskFailed;
}
} // namespace procglass::windows
