#pragma once
#include <algorithm>

namespace procglass {
// A short ease-out in monotonic seconds. A new gesture starts at the currently displayed state.
inline double easedProgress(double start, double now) {
    constexpr double duration = .16;
    const auto remaining = 1.0 - std::clamp((now - start) / duration, 0.0, 1.0);
    return 1.0 - remaining * remaining * remaining;
}
} // namespace procglass
