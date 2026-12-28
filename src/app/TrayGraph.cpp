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
} // namespace

TrayGraph::TrayGraph(int extent, Resource resource, bool light)
    : extent_(std::clamp(extent, minExtent, maxExtent)), resource_(resource), pixels_(extent_ * extent_) {
    setLightTheme(light);
}

void TrayGraph::setLightTheme(bool light) {
    const auto& colors = light ? lightGraphColors : darkGraphColors;
    const auto background = pixel(colors.background);
    if (background == background_)
        return;
    background_ = background;
    trace_ = pixel(colors.resources[static_cast<unsigned>(resource_)]);
    fill_ = background_;
    for (unsigned i = 1; i < fill_.size(); ++i)
        fill_[i] = static_cast<std::uint8_t>(background_[i] + .38 * (trace_[i] - background_[i]));
    std::ranges::fill(pixels_, background_);
    for (int x = 0; x < extent_ - 2; ++x)
        drawColumn(x);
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

    // Only the ends of the retained strip have different neighbors after a shift.
    if (retained > 1)
        drawColumn(0);
    for (int x = std::max(0, retained - 1); x < columns; ++x)
        drawColumn(x);
    return true;
}

void TrayGraph::drawColumn(int x) {
    const int columns = extent_ - 2;
    const auto height = heights_[x];
    if (!height)
        return;
    // Join adjacent peaks inside the taller column. Gaps have no edge to join.
    auto low = height;
    if (x > 0 && heights_[x - 1])
        low = std::min(low, heights_[x - 1]);
    if (x + 1 < columns && heights_[x + 1])
        low = std::min(low, heights_[x + 1]);
    int y = columns + 1 - height;
    for (; y <= columns + 1 - low; ++y)
        pixels_[y * extent_ + x + 1] = trace_;
    for (; y <= columns; ++y)
        pixels_[y * extent_ + x + 1] = fill_;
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
    if (row.showsBuffers()) {
        // No dedicated capacity. Keep a fixed logarithmic scale across scrolling
        // columns and include the latest observed gauge only until it expires.
        const auto latest = history.latestGpuResident(row.slot);
        return advanceColumns(end, [&](Milliseconds begin, Milliseconds finish) {
            double maximum =
                std::isfinite(latest.value) && latest.time < finish && latest.until > begin ? latest.value : -1.;
            history.forMetric(Metric::gpuResident, row.slot, [&](const auto& ring) {
                for (const auto part : ring.intervals(begin, finish))
                    for (const auto& sample : part)
                        maximum = std::max(maximum, sample.value(Metric::gpuResident, row.slot));
            });
            return maximum < 0 ? -1. : std::log2(1 + maximum / 1048576.) / 16.;
        });
    }
    const bool execution = row.resource == Resource::gpu && history.usingGpuCounters(row.slot);
    const bool timed = row.resource == Resource::gpu && !execution && history.timedBusy(row.slot);
    if (execution != execution_ || timed != timedBusy_) {
        execution_ = execution;
        timedBusy_ = timed;
        reset();
    }
    // Do not finalize a column before the driver can return its last peak.
    if (row.showsActivity() && history.timedActivity() == row.slot)
        if (const auto* last = history.latestActivity(row.slot);
            last && end - last->end <= 2 * (last->end - last->begin))
            end = std::min(end, last->end);
    if (timed)
        if (const auto* last = history.latestBusy(row.slot); last && end - last->end <= last->end - last->begin)
            end = std::min(end, last->end);
    auto [first, second, throughput] = series[static_cast<unsigned>(row.resource)];
    if (execution)
        first = Metric::gpuExecution;
    else if (row.showsActivity() && row.monitor == GpuMonitor::clock)
        first = Metric::gpuClock;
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
                        if (first == Metric::gpuClock)
                            value = row.maxClockMHz ? input / row.maxClockMHz : noReading;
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
