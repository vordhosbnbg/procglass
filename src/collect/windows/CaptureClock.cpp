#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "collect/windows/CaptureClock.hpp"
#include <windows.h>

#include <realtimeapiset.h>

namespace procglass::windows {
namespace {
struct NativeClock {
    ULONGLONG boot, awake;
};
NativeClock readClock() {
    ULONGLONG first{}, awake{}, last{};
    QueryInterruptTimePrecise(&first);
    QueryUnbiasedInterruptTimePrecise(&awake);
    QueryInterruptTimePrecise(&last);
    return {first + (last - first) / 2, awake};
}
} // namespace
CaptureClock::CaptureClock() {
    const auto origin = readClock();
    bootOrigin_ = origin.boot;
    awakeOrigin_ = origin.awake;
}
ClockReading CaptureClock::now() const {
    const auto current = readClock();
    return {Milliseconds{static_cast<Milliseconds::rep>((current.boot - bootOrigin_) / 10000)},
            Milliseconds{static_cast<Milliseconds::rep>((current.awake - awakeOrigin_) / 10000)}};
}
} // namespace procglass::windows
