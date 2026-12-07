#include "app/TrayGraph.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace procglass {

void TrayGraph::draw(const CpuHistory& history, Milliseconds end) {
    using namespace std::chrono_literals;
    constexpr int columns = extent - 2;
    constexpr Pixel background{255, 31, 39, 43};
    constexpr Pixel area{255, 47, 105, 108};
    constexpr Pixel peak{255, 133, 220, 207};
    pixels.fill(background);
    std::array<double, columns> peaks;
    peaks.fill(-1.0); // A gap stays blank. Measured zero has a visible baseline.
    const auto begin = end - columns * 1s;
    for (auto segment : history.intervals()) {
        for (const auto& interval : segment) {
            const auto first = std::max(begin, interval.begin);
            const auto last = std::min(end, interval.end);
            if (first >= last) {
                continue;
            }
            const auto left = (first - begin) / 1s;
            const auto right = (last - 1ms - begin) / 1s;
            for (auto x = left; x <= right; ++x) {
                peaks[x] = std::max(peaks[x], interval.busyFraction);
            }
        }
    }
    for (int x = 0; x < columns; ++x) {
        if (peaks[x] < 0) {
            continue;
        }
        const int top = columns - static_cast<int>(std::lround((columns - 1) * peaks[x]));
        for (int y = top; y <= columns; ++y) {
            pixels[y * extent + x + 1] = y == top ? peak : area;
        }
    }
}

} // namespace procglass
