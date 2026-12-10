#include "app/TrayGraph.hpp"

#include "app/ResourceColors.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace procglass {
namespace {
using namespace std::chrono_literals;
constexpr Milliseconds span = 30s;
constexpr TrayGraph::Pixel pixel(unsigned rgb) {
    return {255, static_cast<std::uint8_t>(rgb >> 16), static_cast<std::uint8_t>(rgb >> 8),
            static_cast<std::uint8_t>(rgb)};
}
constexpr const GraphColors& graphColors(bool light) {
    return light ? lightGraphColors : darkGraphColors;
}
TrayGraph::Pixel fillColor(bool light, Resource resource, TrayGraph::Pixel background) {
    const auto primary = pixel(graphColors(light).resources[static_cast<unsigned>(resource)]);
    for (unsigned i = 1; i < background.size(); ++i)
        background[i] = static_cast<std::uint8_t>(background[i] + .38 * (primary[i] - background[i]));
    return background;
}
} // namespace

TrayGraph::TrayGraph(int extent, Resource resource, bool light)
    : extent_(std::clamp(extent, minExtent, maxExtent)), resource_(resource),
      background_(pixel(graphColors(light).background)), fill_(fillColor(light, resource_, background_)),
      pixels_(extent_ * extent_, background_) {}

void TrayGraph::setLightTheme(bool light) {
    const auto background = pixel(graphColors(light).background);
    if (background == background_)
        return;
    const auto previous = std::exchange(background_, background);
    fill_ = fillColor(light, resource_, background_);
    for (auto& pixel : pixels_)
        pixel = pixel == previous ? background_ : fill_;
}

void TrayGraph::reset() {
    completed_.reset();
}

template <class Peak> bool TrayGraph::advanceColumns(Milliseconds end, Peak peak) {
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
    const auto boundary = [columns](Milliseconds::rep slot) {
        return Milliseconds{(slot * span.count() + columns - 1) / columns};
    };
    std::array<std::uint8_t, maxExtent - 2> next;
    std::copy_n(heights_.begin() + advanced, retained, next.begin());
    auto slot = complete - advanced;
    for (int x = retained; x < columns; ++x, ++slot) {
        const double maximum = slot < 0 ? -1 : peak(boundary(slot), boundary(slot + 1));
        next[x] = maximum < 0 ? 0 : 1 + std::lround((columns - 1) * std::min(maximum, 1.));
    }
    // A flat or blank history can step without changing the icon at all.
    if (std::equal(next.begin(), next.begin() + columns, heights_.begin()))
        return false;
    std::copy_n(next.begin(), columns, heights_.begin());
    for (int y = 1; y <= columns; ++y) {
        auto* row = pixels_.data() + y * extent_ + 1;
        if (retained)
            std::memmove(row, row + advanced, retained * sizeof(Pixel));
        std::fill_n(row + retained, advanced, background_);
    }

    for (int x = retained; x < columns; ++x) {
        const int top = columns + 1 - heights_[x];
        for (int y = top; y <= columns; ++y)
            pixels_[y * extent_ + x + 1] = fill_;
    }
    return true;
}

bool TrayGraph::advance(const CpuHistory& history, Milliseconds end) {
    return advanceColumns(end, [&](Milliseconds begin, Milliseconds finish) {
        double maximum = -1; // A gap stays blank. Measured zero has a visible baseline.
        for (const auto segment : history.intervals()) {
            auto first = std::partition_point(segment.begin(), segment.end(),
                                              [begin](const CpuInterval& interval) { return interval.end <= begin; });
            for (; first != segment.end() && first->begin < finish; ++first)
                maximum = std::max(maximum, first->busyFraction);
        }
        return maximum;
    });
}

bool TrayGraph::advance(const HardwareHistory& history, GraphRow row, Milliseconds end) {
    struct Series {
        Metric first, second;
        bool throughput{};
    };
    constexpr std::array<Series, 6> series{{
        {Metric::cpu, Metric::count},
        {Metric::usedRam, Metric::ramTotal},
        {Metric::diskRead, Metric::diskWrite, true},
        {Metric::receive, Metric::transmit, true},
        {Metric::gpuBusy, Metric::count},
        {Metric::vramUsed, Metric::vramTotal},
    }};
    const auto [first, second, throughput] = series[static_cast<unsigned>(row.resource)];
    bool advanced = false, hasHistory = false;
    history.forMetric(
        first, row.slot,
        [&](const auto& ring) {
            hasHistory = true;
            advanced = advanceColumns(end, [&](Milliseconds begin, Milliseconds finish) {
                double maximum = -1;
                for (const auto part : ring.intervals(begin, finish))
                    for (const auto& sample : part) {
                        const double input = sample.value(first, row.slot);
                        double value = input;
                        if (second != Metric::count) {
                            const double output = sample.value(second, row.slot);
                            if (throughput)
                                value = std::isfinite(input) && std::isfinite(output) ? input + output : noReading;
                            else
                                value = output > 0 ? input / output : noReading;
                        }
                        maximum = std::max(maximum, value);
                    }
                // A fixed logarithmic scale keeps older columns unchanged as they move.
                return throughput && maximum >= 0 ? std::log2(1 + maximum / 65536.) / 17. : maximum;
            });
        },
        row.slot);
    return hasHistory ? advanced : advanceColumns(end, [](Milliseconds, Milliseconds) { return -1.; });
}

} // namespace procglass
