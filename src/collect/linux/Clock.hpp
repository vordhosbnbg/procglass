#pragma once
#include "core/IntervalRing.hpp"
#include <time.h>

namespace procglass {
template <typename Duration = Milliseconds> Duration clockTime(clockid_t id) {
    timespec ts{};
    clock_gettime(id, &ts);
    return std::chrono::duration_cast<Duration>(std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec));
}
} // namespace procglass
