#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/CaptureClock.hpp"
#include <windows.h>

#include <cstdlib>
#include <realtimeapiset.h>

namespace procglass::windows {
namespace {
CaptureClock::Origin readClock() {
    ULONGLONG first{}, awake{}, last{};
    QueryInterruptTimePrecise(&first);
    QueryUnbiasedInterruptTimePrecise(&awake);
    QueryInterruptTimePrecise(&last);
    return {first + (last - first) / 2, awake};
}
} // namespace
bool remainedAwake(ClockReading begin, ClockReading end) {
    return end.boot >= begin.boot && end.awake >= begin.awake &&
           std::abs(((end.boot - begin.boot) - (end.awake - begin.awake)).count()) <= 2;
}
CaptureClock::CaptureClock() : origin_(readClock()) {}
bool CaptureClock::alignTo(Origin origin) {
    if (!origin.boot || !origin.awake || origin.boot > origin_.boot || origin.awake > origin_.awake)
        return false;
    origin_ = origin;
    return true;
}
ClockReading CaptureClock::now() const {
    const auto current = readClock();
    return {Milliseconds{static_cast<Milliseconds::rep>((current.boot - origin_.boot) / 10000)},
            Milliseconds{static_cast<Milliseconds::rep>((current.awake - origin_.awake) / 10000)}};
}
} // namespace procglass::windows
