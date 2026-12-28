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
                                               Milliseconds time, bool live = false) {
    auto result = history.deviceObservation(scope.resource, scope.device, time);
    if ((history.hasWindowsProcesses() || scope.gpuBuffers) && result.reading) {
        const auto& frame = *result.reading;
        if (frame.interval && !live) {
            if (time >= frame.end)
                result.reading = nullptr;
        } else if (time - (frame.interval ? frame.end : frame.begin) >= clientAgeLimit(scope.resource, frame))
            result.reading = nullptr;
    }
    return result;
}
} // namespace procglass
