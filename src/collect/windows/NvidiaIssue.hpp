#pragma once

#include <cstdint>

namespace procglass::windows {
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
};
constexpr bool canRequestElevation(NvidiaIssue issue) {
    return issue == NvidiaIssue::accessDenied || issue == NvidiaIssue::elevationCancelled ||
           issue == NvidiaIssue::elevationFailed || issue == NvidiaIssue::helperStopped;
}
} // namespace procglass::windows
