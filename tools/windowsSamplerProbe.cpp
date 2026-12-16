#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/Recorder.hpp"
#include "core/HardwareSummary.hpp"
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <bitset>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <string_view>

namespace {
std::atomic<std::uint64_t> allocations{};
std::atomic<bool> instrument{};
// Only the native steady-state experiment records allocation call sites. The
// fixed log never wraps and is inspected after all recorder threads join.
struct Allocation {
    std::size_t size{};
    void* callers[6]{};
    unsigned depth{};
};
constexpr unsigned siteLimit = 32768;
std::unique_ptr<Allocation[]> sites;
struct Diagnostics {
    struct Bracket {
        std::uint64_t begin, end;
    };
    std::array<Bracket, procglass::WorkloadHistory::fastFrameLimit> queries;
    unsigned count{}, omitted{}, denied{}, peakRetained{};
    DWORD peakHandles{};
    std::uint64_t warmed{}, last{};
};
Diagnostics diagnosticScans;
void inspectScan(const procglass::windows::ProcessCoverage& scan) {
    auto& d = diagnosticScans;
    if (d.count < d.queries.size())
        d.queries[d.count] = {scan.queryBegin, scan.queryEnd};
    ++d.count;
    d.denied += scan.exitDenied;
    d.omitted += scan.exitOmitted;
    d.peakRetained = std::max(d.peakRetained, scan.retainedHandles);
    DWORD handles{};
    if (GetProcessHandleCount(GetCurrentProcess(), &handles))
        d.peakHandles = std::max(d.peakHandles, handles);
    d.last = allocations.load(std::memory_order_relaxed);
    if (d.count <= 4)
        d.warmed = d.last;
}
} // namespace
void* operator new(std::size_t size) {
    if (instrument.load(std::memory_order_relaxed)) {
        const auto i = allocations.fetch_add(1, std::memory_order_relaxed);
        if (sites && i < siteLimit) {
            auto& site = sites[i];
            site.size = size;
            site.depth = CaptureStackBackTrace(1, 6, site.callers, nullptr);
        }
    }
    if (auto* memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept {
    std::free(memory);
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete[](void* memory) noexcept {
    ::operator delete(memory);
}
void operator delete(void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}
void operator delete[](void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}
namespace {
double cpuMilliseconds() {
    FILETIME creation{}, exit{}, kernel{}, user{};
    const auto ticks = [](FILETIME t) { return (std::uint64_t{t.dwHighDateTime} << 32) + t.dwLowDateTime; };
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return -1;
    return (ticks(kernel) + ticks(user)) / 10000.;
}
double privateMiB() {
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                 sizeof(memory)))
        return -1;
    return memory.PrivateUsage / 1048576.;
}
// Count ordinary C++ allocations on every thread, including a complete
// publication into a retained reader. Do not mix instrumentation with timings.
int steady(bool fast) {
    using namespace procglass;
    using namespace std::chrono_literals;
    CpuSnapshot snapshot;
    WorkloadHistory work(windows::Recorder::processFrames(fast));
    sites = std::make_unique<Allocation[]>(siteLimit);
    std::array<std::uint64_t, 8> failures{};
    std::size_t failed{};
    std::array<SubjectRef, WorkloadHistory::samplesPerFrame> previous{};
    auto recorder = windows::Recorder::start(true, {}, {}, fast);
    if (!recorder)
        return 1;
    auto& source = **recorder;
    Milliseconds last{-1}, unchangedSince{};
    unsigned stable{}, changed{}, churn{}, longest{}, consecutive{}, allocating{};
    std::size_t count{};
    std::uint64_t prior{}, stableAllocs{}, otherAllocs{};
    const auto period = windows::Recorder::processPeriod(fast);
    instrument = true;
    while (last < 40s) {
        if (WaitForSingleObject(source.notification(), 3000) != WAIT_OBJECT_0 ||
            !source.readLatest(snapshot, true, &work))
            return 1;
        if (!work.frameCount())
            continue;
        const auto& frame = work.frame(work.frameCount() - 1);
        if (frame.end == last)
            continue;
        const auto live = frame.liveSamples();
        if (live.size() > previous.size())
            return 1;
        bool same = last == frame.begin && live.size() == count && live.size() == frame.samples.size() &&
                    frame.coverage.processScan && !frame.coverage.missedProcesses && !frame.coverage.omitted;
        count = live.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto ref = work.metadata(live[i].subject).ref;
            same &= previous[i] == ref;
            previous[i] = ref;
        }
        last = frame.end;
        const auto now = allocations.load(std::memory_order_relaxed);
        if (!same) {
            unchangedSince = last;
            ++churn;
        }
        if (frame.begin >= 10s) {
            if (frame.begin - unchangedSince >= 2s) {
                ++stable;
                stableAllocs += now - prior;
                if (now != prior) {
                    ++allocating;
                    for (auto i = prior; i < now && failed < failures.size(); ++i)
                        failures[failed++] = i;
                    if (allocating <= 5)
                        std::printf("stable_end_ms=%lld allocations=%llu live=%zu\n", last.count(), now - prior, count);
                }
                longest = std::max(longest, ++consecutive);
            } else {
                ++changed;
                consecutive = 0;
                otherAllocs += now - prior;
            }
        }
        prior = now;
    }
    instrument = false;
    const auto stats = source.statistics();
    recorder->reset();
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    for (auto i : std::span(failures).first(failed)) {
        if (i >= siteLimit) {
            std::puts("allocation site log full");
            break;
        }
        const auto& site = sites[i];
        std::printf("allocation_bytes=%zu rva=", site.size);
        for (auto* pc : std::span(site.callers).first(site.depth))
            std::printf(" 0x%llx", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pc) - base));
        std::putchar('\n');
    }
    std::printf("period_ms=%lld elapsed_ms=%lld scans=%llu snapshots=%llu changes=%u stable=%u longest=%u "
                "stable_allocs=%llu allocating_intervals=%u other=%u other_allocs=%llu live=%zu\n",
                period.count(), last.count(), stats.scans, stats.snapshots, churn, stable, longest, stableAllocs,
                allocating, changed, otherAllocs, count);
    return stable && stats.scans == stats.snapshots && !stableAllocs ? 0 : 1;
}

struct Observed {
    double cpu{};
    unsigned scans{}, deltas{}, exits{};
    procglass::Milliseconds first{}, last{};
};
} // namespace

// Keep the main thread asleep during timing. Publish the entire archive once, after stdin closes.
int main(int argc, char** argv) {
    using namespace procglass;
    using namespace std::chrono_literals;
    const std::string_view prefix = argc >= 2 ? argv[1] : "";
    const std::string_view mode = argc >= 3 ? argv[2] : "500";
    if (prefix == "--worker") {
        unsigned duration{};
        const auto end = mode.data() + mode.size();
        const auto result = std::from_chars(mode.data(), end, duration);
        if (result.ec != std::errc{} || result.ptr != end || !duration || duration > 5000)
            return 2;
        const auto start = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - start < Milliseconds{duration}) {
        }
        return 0;
    }
    if (prefix == "--steady" && argc == 3 && (mode == "100" || mode == "500"))
        return steady(mode == "100");
    const bool diagnose = argc == 4 && std::string_view(argv[3]) == "--diagnose";
    if ((argc > 3 && !diagnose) || (mode != "100" && mode != "500"))
        return 2;
    const bool fast = mode == "100";
    instrument = diagnose;
    auto recorder = windows::Recorder::start(true, {}, {}, fast, diagnose ? inspectScan : nullptr);
    if (!recorder) {
        std::fprintf(stderr, "%s\n", recorder.error().c_str());
        return 1;
    }
    const double cpuStart = cpuMilliseconds();
    std::puts("Ready");
    std::fflush(stdout);
    std::getchar();
    const double cpu = cpuMilliseconds() - cpuStart, memory = privateMiB();
    const auto stats = (*recorder)->statistics();
    instrument = false;
    const auto percentile = [&](unsigned pct) {
        std::uint64_t cumulative{};
        for (unsigned i = 0; i < stats.scanMilliseconds.size(); ++i) {
            cumulative += stats.scanMilliseconds[i];
            if (cumulative * 100 >= stats.scans * pct)
                return i;
        }
        return 0u;
    };
    CpuSnapshot snapshot;
    WorkloadHistory work(windows::Recorder::processFrames(fast));
    if (!(*recorder)->readLatest(snapshot, true, &work))
        return 1;
    std::printf("period_ms=%s cpu_ms=%.2f private_MiB=%.2f published_MiB=%.2f timer_wakes=%llu scans=%llu "
                "snapshots=%llu missed=%llu denied=%llu discovered=%llu median_ms=%u p95_ms=%u\n",
                mode.data(), cpu, memory, privateMiB(), stats.timerWakes, stats.scans, stats.snapshots, stats.missed,
                stats.accessDenied, stats.discovered, percentile(50), percentile(95));
    recorder->reset();
    if (diagnose) {
        const auto& d = diagnosticScans;
        if (d.count > d.queries.size() || d.count < 5 || !d.peakHandles || stats.snapshots != stats.scans)
            return 1;
        std::printf("allocations=%llu peak_handles=%lu peak_retained=%u exit_denied=%u exit_omitted=%u\n",
                    static_cast<unsigned long long>(d.last - d.warmed), d.peakHandles, d.peakRetained, d.denied,
                    d.omitted);
        for (const auto& query : std::span(d.queries).first(d.count))
            std::printf("query_begin=%llu query_end=%llu\n", static_cast<unsigned long long>(query.begin),
                        static_cast<unsigned long long>(query.end));
    }

    const auto summary = snapshot.history.summarize(0ms, snapshot.end);
    double peakCores{};
    std::size_t matchedFrames{}, peakProcesses{}, peakBuilds{};
    std::map<ProcessKey, Observed> workers;
    for (std::size_t i = 0; i < work.frameCount(); ++i) {
        const auto& frame = work.frame(i);
        std::size_t processes{};
        std::bitset<WorkloadHistory::catalogLimit> builds;
        double cores{};
        for (const auto& sample : frame.samples) {
            const auto& meta = work.metadata(sample.subject);
            if (meta.name() == "procglass_sampler_probe.exe" && meta.process.pid != GetCurrentProcessId()) {
                auto& w = workers[meta.process];
                if (&sample >= frame.samples.data() + frame.liveSamples().size())
                    ++w.exits;
                else {
                    if (!w.scans++)
                        w.first = frame.end;
                    w.last = frame.end;
                }
                if (std::isfinite(sample.cpuCores)) {
                    ++w.deltas;
                    w.cpu += sample.cpuCores * (frame.end - frame.begin).count();
                }
            }
            if (!work.metadata(sample.subject).name().starts_with(prefix) || !std::isfinite(sample.cpuCores))
                continue;
            ++processes;
            cores += sample.cpuCores;
            const auto job = work.metadata(sample.subject).lane;
            if (sample.cpuCores > 0 && work.metadata(job).name() == "cmake.exe")
                builds.set(job);
        }
        peakBuilds = std::max(peakBuilds, builds.count());
        matchedFrames += processes != 0;
        peakCores = std::max(peakCores, cores);
        peakProcesses = std::max(peakProcesses, processes);
    }
    for (const auto& [key, w] : workers)
        std::printf("worker=%u start=%llu scans=%u deltas=%u exits=%u first_ms=%lld last_ms=%lld cpu_ms=%.2f\n",
                    key.pid, static_cast<unsigned long long>(key.started), w.scans, w.deltas, w.exits, w.first.count(),
                    w.last.count(), w.cpu);
    const auto diagnostic = [&](Metric metric) {
        return summarizeHardware(snapshot.hardware, metric, std::max(0ms, snapshot.end - CpuSnapshot::retention),
                                 snapshot.end);
    };
    const auto ready = diagnostic(Metric::readyThreads), outstanding = diagnostic(Metric::outstandingIo);
    const auto low = diagnostic(Metric::lowMemory);
    std::printf("ready_mean=%.2f ready_peak=%.0f outstanding_mean=%.2f outstanding_peak=%.0f low_memory=%.0f "
                "ready_ms=%lld disk_ms=%lld memory_ms=%lld\n",
                ready.mean, ready.peak, outstanding.mean, outstanding.peak, low.peak,
                static_cast<long long>(ready.covered.count()), static_cast<long long>(outstanding.covered.count()),
                static_cast<long long>(low.covered.count()));
    std::printf("end_ms=%lld covered_ms=%lld frames=%zu matching_frames=%zu peak_processes=%zu peak_cores=%.2f "
                "concurrent_cmake_jobs=%zu\n",
                static_cast<long long>(snapshot.end.count()), static_cast<long long>(summary.covered.count()),
                work.frameCount(), matchedFrames, peakProcesses, peakCores, peakBuilds);
    return summary.covered > 0ms && matchedFrames ? 0 : 1;
}
