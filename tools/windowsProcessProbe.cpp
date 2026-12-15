#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/ProcessScan.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>

namespace {
std::uint64_t ticks(FILETIME value) {
    return (std::uint64_t{value.dwHighDateTime} << 32) | value.dwLowDateTime;
}
std::uint64_t processTicks() {
    FILETIME created{}, exited{}, kernel{}, user{};
    return GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) ? ticks(kernel) + ticks(user) : 0;
}
} // namespace

int main(int argc, char** argv) {
    using namespace std::chrono;
    if (argc != 2 && (argc != 3 || std::string_view(argv[2]) != "--snapshot"))
        return 2;
    const std::string_view argument = argv[1];
    int interval{};
    const auto parsed = std::from_chars(argument.data(), argument.data() + argument.size(), interval);
    if (parsed.ec != std::errc{} || parsed.ptr != argument.data() + argument.size() || interval < 100 ||
        interval > 4000)
        return 2;
    using procglass::windows::ProcessReader;
    procglass::windows::ProcessScan scan(argc == 3 ? ProcessReader::snapshot : ProcessReader::handles);
    for (unsigned i = 0; i < 3; ++i)
        if (!scan.sample() || scan.coverage().snapshot != (argc == 3))
            return 1;
    std::array<double, 120> scans{};
    const auto count = static_cast<std::size_t>(12000 / interval);
    const auto start = steady_clock::now(), stop = start + milliseconds(interval * count);
    const auto cpuStart = processTicks();
    for (std::size_t i = 0; i < count; ++i) {
        std::this_thread::sleep_until(start + milliseconds(interval * i));
        const auto before = steady_clock::now();
        if (!scan.sample() || scan.coverage().snapshot != (argc == 3))
            return 1;
        scans[i] = duration<double, std::milli>(steady_clock::now() - before).count();
    }
    std::this_thread::sleep_until(stop);
    const double seconds = duration<double>(steady_clock::now() - start).count();
    const auto cpu = processTicks() - cpuStart;
    std::ranges::sort(std::span(scans).first(count));
    const auto coverage = scan.coverage();
    std::printf("%s, %d ms cadence, %zu scans, %zu/%u measured, %.2f ms CPU/s, %.2f/%.2f ms p50/p95 scan wall\n",
                coverage.snapshot ? "snapshot" : "handles", interval, count, scan.processes().size(),
                coverage.discovered, cpu / 10000.0 / seconds, scans[count / 2], scans[(count * 95 - 1) / 100]);
}
