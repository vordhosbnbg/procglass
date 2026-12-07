#include "app/HardwarePlot.hpp"

#include <cstdio>
#include <ctime>

using namespace procglass;
using namespace std::chrono_literals;

namespace {
double threadNanoseconds() {
    timespec stamp{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &stamp);
    return 1e9 * stamp.tv_sec + stamp.tv_nsec;
}

bool measure(int pixels, bool markPeaks) {
    constexpr unsigned warmup = 3001, advances = 3000;
    constexpr unsigned metrics = static_cast<unsigned>(Metric::gpuBusy);
    constexpr unsigned mask = (1u << metrics) - 1;
    std::array<double, 7> times{};
    HardwareHistory history(warmup);
    HardwarePlot plot;
    double checksum = 0;
    for (unsigned i = 0; i < warmup + advances * times.size(); ++i) {
        const auto end = (i + 1) * 100ms;
        HardwareInterval sample{end - 100ms, end, {}};
        for (unsigned m = 0; m < metrics; ++m)
            sample.measured[static_cast<Metric>(m)] = (i / (m % 4 + 1) * (m + 1)) % 97;
        if (!history.append(sample))
            return false;
        const double start = threadNanoseconds();
        plot.prepare(history, {end - 30s, end}, pixels, 0, primaryIoDevice, mask, markPeaks);
        const double elapsed = threadNanoseconds() - start;
        if (i < warmup)
            continue;
        times[(i - warmup) / advances] += elapsed / advances;
        const auto metric = static_cast<Metric>(i % metrics);
        const auto spans = plot.spans(metric);
        checksum += spans.size() + spans[0].peak + spans[spans.size() - 1].peak + plot.peak(metric) +
                    plot.recordedPeaks(metric).entries().size();
    }
    std::ranges::sort(times);
    std::printf("pixels=%d peak_labels=%d ns_per_advance=%.0f range=%.0f..%.0f checksum=%.0f\n", pixels, markPeaks,
                times[times.size() / 2], times.front(), times.back(), checksum);
    return true;
}
} // namespace

int main() {
    for (int pixels : {900, 24})
        for (bool peaks : {false, true})
            if (!measure(pixels, peaks))
                return 1;
}
