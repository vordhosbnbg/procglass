#pragma once
#include "core/WorkloadRanking.hpp"

namespace procglass {
// Windows publishes GPU and VRAM observations independently. A process scan can be late
// without extending the period for which a previous device reading is useful.
inline constexpr Milliseconds clientAgeLimit(Resource resource, const DeviceWorkFrame& frame) {
    if (frame.period.count() > 0)
        return 2 * frame.period;
    return Milliseconds{resource == Resource::gpu ? 2000 : 4000};
}
inline DeviceWorkObservation clientObservation(const WorkloadHistory& history, ContributorScope scope,
                                               Milliseconds time) {
    auto result = history.deviceObservation(scope.resource, scope.device, time);
    if (history.hasWindowsProcesses() && result.reading &&
        time - result.reading->begin >= clientAgeLimit(scope.resource, *result.reading))
        result.reading = nullptr;
    return result;
}
} // namespace procglass
