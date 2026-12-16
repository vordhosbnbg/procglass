#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NetworkScan.hpp"
#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/ProcessSnapshot.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <thread>

namespace {
using namespace procglass;
using namespace procglass::windows;
using namespace std::chrono_literals;

std::uint64_t ticks(FILETIME value) {
    return (std::uint64_t{value.dwHighDateTime} << 32) | value.dwLowDateTime;
}

bool selfTest() {
    using namespace procglass::windows::detail;
    const NetworkCounters full{0x100000001ull, 0x200000002ull};
    if (decodeNetworkCounters(26099, 0, 16, full) || decodeNetworkCounters(26100, 0, 16, full) != full ||
        decodeNetworkCounters(26200, 0, 16, {}) != NetworkCounters{} || decodeNetworkCounters(26200, 0, 8, full) ||
        decodeNetworkCounters(26200, 0, 24, full) || decodeNetworkCounters(26200, 1, 16, full) ||
        decodeNetworkCounters(26200, static_cast<LONG>(0xc0000003u), 16, {}) !=
            std::unexpected(NetworkError::unavailable) ||
        decodeNetworkCounters(26200, static_cast<LONG>(0xc0000022u), 0, {}) != std::unexpected(NetworkError::denied))
        return false;
    NetworkScan scan;
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return false;
    ProcessObservation task;
    task.key = {GetCurrentProcessId(), ticks(created)};
    const auto tasks = std::span(&task, 1);
    const auto first = scan.read(tasks, 0ms);
    if (!scan.coverage().supported)
        return first.empty() && scan.coverage().missing == 1 && !scan.coverage().retained;
    if (first.size() != 1 || first[0].key != task.key || scan.coverage().opened != 1 ||
        scan.read(tasks, 100ms).size() != 1 || scan.coverage().opened || scan.coverage().reused != 1)
        return false;
    // The old handle cannot follow the PID to a different creation time.
    ++task.key.started;
    if (!scan.read(tasks, 200ms).empty() || scan.coverage().missing != 1 || scan.coverage().retained)
        return false;
    --task.key.started;
    if (scan.read(tasks, 300ms).size() != 1 || !scan.read({}, 400ms).empty() || scan.coverage().retained)
        return false;
    const auto restricted = ownHandle(OpenProcess(SYNCHRONIZE, FALSE, task.key.pid));
    return restricted && readNetworkCounters(restricted.get()) == std::unexpected(NetworkError::denied);
}

struct Cost {
    NetworkScan scan;
    std::array<double, 120> us{};
    std::uint64_t cpu{}, measured{}, denied{}, missing{}, opened{}, reused{}, cached{};
    unsigned peak{};
    explicit Cost(NetworkHandles handles) : scan(handles) {}
    static std::uint64_t threadCpu() {
        FILETIME created{}, exited{}, kernel{}, user{};
        GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
        return ticks(user) + ticks(kernel);
    }
    void sample(std::span<const ProcessObservation> tasks, Milliseconds now, unsigned i) {
        const auto start = threadCpu();
        const auto begin = std::chrono::steady_clock::now();
        const auto values = scan.read(tasks, now);
        us[i] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count();
        cpu += threadCpu() - start;
        const auto stats = scan.coverage();
        measured += values.size();
        denied += stats.denied;
        missing += stats.missing;
        opened += stats.opened;
        cached += stats.cachedDenials;
        reused += stats.reused;
        peak = std::max(peak, stats.retained);
    }
    void report(const char* label, double elapsed) {
        std::ranges::sort(us);
        std::printf("%s measured=%llu denied=%llu missing=%llu opened=%llu reused=%llu cached_denials=%llu "
                    "peak_handles=%u p50_us=%.2f p95_us=%.2f p99_us=%.2f cpu_ms_s=%.2f\n",
                    label, measured, denied, missing, opened, reused, cached, peak, us[59], us[113], us[118],
                    cpu / 10000. / elapsed);
    }
};

bool measure(Milliseconds period) {
    ProcessScan processes(ProcessReader::snapshot);
    Cost fresh(NetworkHandles::reopen), reused(NetworkHandles::reuse);
    CaptureClock clock;
    if (!processes.sample() || reused.scan.read(processes.processes(), clock.now().boot).empty())
        return false;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < fresh.us.size(); ++i) {
        std::this_thread::sleep_until(start + (i + 1) * period);
        if (!processes.sample() || !processes.coverage().snapshot)
            return false;
        const auto now = clock.now().boot;
        (i % 2 ? reused : fresh).sample(processes.processes(), now, i);
        (i % 2 ? fresh : reused).sample(processes.processes(), now, i);
    }
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("build=%u period_ms=%lld elapsed_s=%.3f scans=%zu\n", windows::detail::systemBuild(), period.count(),
                seconds, fresh.us.size());
    fresh.report("reopen", seconds);
    reused.report("reuse", seconds);
    return fresh.measured && reused.measured && reused.peak <= NetworkScan::handleLimit;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--self-test")
        return selfTest() ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "--measure") {
        const std::string_view ms = argv[2];
        if (ms == "100" || ms == "500")
            return measure(ms == "100" ? 100ms : 500ms) ? 0 : 1;
    }
    std::fputs("Use --self-test or --measure 100|500.\n", stderr);
    return 2;
}
