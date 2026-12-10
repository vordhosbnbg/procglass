#include "app/TrayGraph.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace procglass {
namespace {
using namespace std::chrono_literals;
constexpr Milliseconds span = 30s;
constexpr TrayGraph::Pixel background{255, 31, 39, 43};
constexpr TrayGraph::Pixel area{255, 47, 105, 108};
constexpr TrayGraph::Pixel peak{255, 133, 220, 207};
} // namespace

TrayGraph::TrayGraph(int extent)
    : extent_(std::clamp(extent, minExtent, maxExtent)), pixels_(extent_ * extent_, background) {}

bool TrayGraph::advance(const CpuHistory& history, Milliseconds end) {
    const int columns = extent_ - 2;
    // Anchor columns to capture time, including widths that do not divide 30 seconds exactly.
    const auto complete = std::max(0ms, end).count() * columns / span.count();
    if (complete == completed_)
        return false;
    const int advanced = completed_ && complete > *completed_
                             ? static_cast<int>(std::min<Milliseconds::rep>(complete - *completed_, columns))
                             : columns;
    completed_ = complete;
    const int retained = columns - advanced;
    for (int y = 1; y <= columns; ++y) {
        auto* row = pixels_.data() + y * extent_ + 1;
        if (retained)
            std::memmove(row, row + advanced, retained * sizeof(Pixel));
        std::fill_n(row + retained, advanced, background);
    }

    const auto boundary = [columns](Milliseconds::rep slot) {
        return Milliseconds{(slot * span.count() + columns - 1) / columns};
    };
    const auto segments = history.intervals();
    auto slot = complete - columns + retained;
    for (int x = retained + 1; x <= columns; ++x, ++slot) {
        if (slot < 0)
            continue;
        const auto begin = boundary(slot);
        const auto finish = boundary(slot + 1);
        double maximum = -1.0; // A gap stays blank. Measured zero has a visible baseline.
        for (const auto segment : segments) {
            auto first = std::partition_point(segment.begin(), segment.end(),
                                              [begin](const CpuInterval& interval) { return interval.end <= begin; });
            for (; first != segment.end() && first->begin < finish; ++first)
                maximum = std::max(maximum, first->busyFraction);
        }
        if (maximum < 0)
            continue;
        const int top = columns - static_cast<int>(std::lround((columns - 1) * maximum));
        for (int y = top; y <= columns; ++y)
            pixels_[y * extent_ + x] = y == top ? peak : area;
    }
    return true;
}

} // namespace procglass
