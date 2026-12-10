#include "app/FrameWork.hpp"
#include "app/HardwarePlot.hpp"

#include <cstdio>
#include <ctime>
#include <string_view>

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
        plot.prepare(history, {end - 30s, end}, pixels, 0, primaryIoDevice, mask, markPeaks ? mask : 0);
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
enum class StackMode { follow, seek, append, zoom };

bool measureStack(int pixels, StackMode mode, const char* name) {
    constexpr int advances = 6000;
    std::array<double, 7> times{};
    std::uint64_t checksum = 0, scans = 0;
    for (auto& time : times) {
        CpuStackHistory history;
        CpuStackPlot plot;
        int samples = 0;
        const auto append = [&] {
            std::array<std::uint8_t, 32> row;
            for (unsigned cpu = 0; cpu < row.size(); ++cpu)
                row[cpu] = (samples * 7 + cpu * 3) % 201;
            const auto begin = samples++ * 100ms;
            return history.append(begin, begin + 100ms, row);
        };
        for (unsigned i = 0; i < history.capacity(); ++i)
            if (!append())
                return false;
        const auto rangeAt = [&](int i) {
            auto end = samples * 100ms;
            if (mode == StackMode::follow)
                end -= 100ms - (i % 12) * 8ms;
            if (mode == StackMode::seek)
                end -= ((i * 37) % 21013) * 10ms;
            const auto extra = mode == StackMode::zoom ? (i % 61) * 311ms : 0ms;
            return TimeRange{end - 30s - extra, end};
        };
        plot.prepare(history, rangeAt(0), pixels);
        for (int i = 0; i < advances; ++i) {
            if ((mode == StackMode::append || (mode == StackMode::follow && i % 12 == 0)) && !append())
                return false;
            FrameWork work;
            FrameWork::current = &work;
            const auto start = threadNanoseconds();
            plot.prepare(history, rangeAt(i), pixels, mode == StackMode::zoom);
            time += threadNanoseconds() - start;
            FrameWork::current = nullptr;
            scans += work.plotScans;
            std::uint64_t last = 0;
            for (auto part : plot.parts()) {
                if (part.empty())
                    continue;
                if (!last)
                    checksum += part.front().peak.serial;
                last = part.back().peak.serial;
            }
            checksum += last;
        }
        time /= advances;
    }
    std::ranges::sort(times);
    std::printf("stack=%s pixels=%d ns_per_query=%.0f scans=%llu checksum=%llu\n", name, pixels,
                times[times.size() / 2], static_cast<unsigned long long>(scans),
                static_cast<unsigned long long>(checksum));
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--stack") {
        for (int pixels : {900, 24})
            if (!measureStack(pixels, StackMode::follow, "follow") || !measureStack(pixels, StackMode::seek, "seek") ||
                !measureStack(pixels, StackMode::append, "append") || !measureStack(pixels, StackMode::zoom, "zoom"))
                return 1;
        return 0;
    }
    if (argc != 1) {
        std::fputs("Usage: procglass_hardware_plot_probe [--stack]\n", stderr);
        return 2;
    }
    for (int pixels : {900, 24})
        for (bool peaks : {false, true})
            if (!measure(pixels, peaks))
                return 1;
}
