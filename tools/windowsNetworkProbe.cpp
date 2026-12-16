#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/IoSampler.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NetworkScan.hpp"
#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/ProcessSnapshot.hpp"
#include "collect/windows/Recorder.hpp"
#include "core/WorkloadRanking.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ranges>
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
    const auto coverage = scan.coverage();
    const auto build = systemBuild();
    const auto probe = readNetworkCounters(GetCurrentProcess());
    std::printf("build=%u process_network=%s opened=%u missing=%u\n", build,
                coverage.supported ? "available" : "unavailable", coverage.opened, coverage.missing);
    if (coverage.supported != probe.has_value() ||
        (build < 26100 && probe != std::unexpected(NetworkError::unavailable)))
        return false;
    if (!coverage.supported)
        return first.empty() && scan.exits().empty() && coverage.missing == 1 && !coverage.denied && !coverage.opened &&
               !coverage.retained && scan.read({}, 100ms).empty() && scan.exits().empty() && !scan.coverage().missing;
    if (first.size() != 1 || first[0].key != task.key || scan.coverage().opened != 1 ||
        scan.read(tasks, 100ms).size() != 1 || scan.coverage().opened || scan.coverage().reused != 1)
        return false;
    // The old handle cannot follow the PID to a different creation time.
    ++task.key.started;
    if (!scan.read(tasks, 200ms).empty() || scan.coverage().missing != 1 || scan.coverage().retained ||
        !scan.exits().empty())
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

std::atomic<LONGLONG> beforeNetwork{};
LONGLONG stamp() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

// Hold an independent, lifetime-checked reference handle for each socket
// worker, including when its counters are read after exit.
struct ProcessReference {
    windows::detail::NativeHandle handle;
    NetworkCounters start{}, observed{};

    bool open(ProcessKey key) {
        handle =
            windows::detail::ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, key.pid));
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!handle || !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user) ||
            ticks(created) != key.started)
            return false;
        const auto initial = windows::detail::readNetworkCounters(handle.get());
        if (!initial || WaitForSingleObject(handle.get(), 0) != WAIT_TIMEOUT)
            return false;
        start = *initial;
        return true;
    }

    bool read(DWORD state = WAIT_OBJECT_0) {
        if (WaitForSingleObject(handle.get(), 0) != state)
            return false;
        const auto result = windows::detail::readNetworkCounters(handle.get());
        if (!result || result->received < start.received || result->sent < start.sent)
            return false;
        observed = {result->received - start.received, result->sent - start.sent};
        return true;
    }
};

// Process and network scans have independent midpoints. Wait for the next
// network interval and reject gaps before comparing timed socket operations.
const NetworkFrame* nextWindow(Recorder& recorder, CpuSnapshot& snapshot, WorkloadHistory& work, Milliseconds last) {
    const auto deadline = GetTickCount64() + 5000;
    while (GetTickCount64() <= deadline) {
        if (WaitForSingleObject(recorder.notification(), 1000) != WAIT_OBJECT_0 ||
            !recorder.readLatest(snapshot, true, &work))
            return nullptr;
        const auto parts = work.network().intervals();
        const auto tail = parts[1].empty() ? parts[0] : parts[1];
        if (!tail.empty() && work.frameCount() > 3 && tail.back().end > last)
            return last < 0ms || tail.back().begin == last ? &tail.back() : nullptr;
    }
    return nullptr;
}

bool resolve(const WorkloadHistory& work, char** roles, std::span<SubjectRef> subjects) {
    const auto stride = subjects.size() / 2;
    const auto live = work.frame(work.frameCount() - 1).liveSamples();
    for (std::size_t i = 0; i < subjects.size(); ++i) {
        unsigned pid{};
        const std::string_view text = roles[i];
        const auto result = std::from_chars(text.data(), text.data() + text.size(), pid);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || !pid)
            return false;
        for (const auto& sample : live) {
            const auto& m = work.metadata(sample.subject);
            if (m.process.pid == pid)
                subjects[i] = m.ref;
        }
        if (!work.contains(subjects[i]) || work.metadata(subjects[i].slot).lane != subjects[i / stride * stride].slot ||
            std::ranges::contains(subjects.first(i), subjects[i]))
            return false;
    }
    return true;
}

// One socket per job. Even a single byte during a zero-window probe must
// remain with the right lifetime and direction, regardless of other jobs.
struct FlowEndpoint {
    ProcessReference reference;
    SubjectRef root, worker;
    NetworkCounters total{};
    bool open(const WorkloadHistory& work, SubjectRef job, SubjectRef endpoint) {
        root = job;
        worker = endpoint;
        return reference.open(work.metadata(worker.slot).process);
    }

    bool inspect(const WorkloadHistory& work, const NetworkFrame& frame, const HoverContributors& hover,
                 const WorkloadRanking& point, const WorkloadRanking& range) {
        if (!work.contains(root) || !work.contains(worker) || !reference.read(WAIT_TIMEOUT))
            return false;
        const auto delta = point.memberIo(worker.slot);
        const auto seconds = (frame.end - frame.begin).count() / 1000.;
        const auto rx = std::llround(delta.input * seconds);
        const auto tx = std::llround(delta.output * seconds);
        const auto* leader = hover.networkLeader(work, frame, root.slot);
        if (rx || tx) {
            if (!leader || leader->subject != worker.slot || point.busiestMember(root.slot) != worker.slot ||
                leader->received != delta.input || leader->sent != delta.output)
                return false;
        } else if (leader)
            return false;
        total.received += static_cast<std::uint64_t>(rx);
        total.sent += static_cast<std::uint64_t>(tx);
        const auto accumulated = range.memberIo(worker.slot);
        if (std::llround(accumulated.input) != static_cast<long long>(total.received) ||
            std::llround(accumulated.output) != static_cast<long long>(total.sent) ||
            ((total.received || total.sent) && range.busiestMember(root.slot) != worker.slot))
            return false;
        std::printf(" %lld %lld %llu %llu", rx, tx, reference.observed.received, reference.observed.sent);
        return true;
    }
};

bool transport(char** roles, Milliseconds period, bool links) {
    DeviceNames names;
    IoSampler io(names);
    TrackingSources sources;
    for (std::size_t i = 0; i < names.interfaces.size(); ++i)
        if (names.interfaces[i].kind == DeviceKind::interface)
            sources.interfaces.set(i);
    IoCounters disks, current, previous;
    auto starting =
        Recorder::start(true, {}, {}, period == 100ms, [](const ProcessCoverage&) { beforeNetwork = stamp(); });
    if (!starting)
        return false;
    WorkloadHistory work;
    CpuSnapshot snapshot;
    HoverContributors hover;
    WorkloadRanking point, range;
    std::array<FlowEndpoint, 2> endpoints;
    Milliseconds last{-1}, first{};
    for (unsigned step = 0; step <= 3000 / period.count(); ++step) {
        const auto* window = nextWindow(**starting, snapshot, work, last);
        const auto published = stamp();
        const auto lowerBound = beforeNetwork.load();
        if (!window || lowerBound >= published)
            return false;
        last = window->end;
        const auto ioBegin = stamp();
        io.read(sources, disks, current);
        const auto ioEnd = stamp();
        std::printf("%u %lld %lld %lld %lld %u %u %u %u %u %lld %lld", step, lowerBound, published,
                    window->begin.count(), last.count(), window->measured, window->denied, window->missing,
                    window->exited, window->omitted, ioBegin, ioEnd);
        if (!step) {
            std::array<SubjectRef, 4> subjects{};
            if (!resolve(work, roles, subjects))
                return false;
            for (std::size_t i = 0; i < endpoints.size(); ++i) {
                if (!endpoints[i].open(work, subjects[2 * i], subjects[2 * i + 1]))
                    return false;
                std::printf(" 0 0 0 0");
            }
            first = last;
        } else {
            hover.prepareNetwork(work, *window);
            point.prepare(work, snapshot.hardware, snapshot.end, window->begin, window->begin, Resource::network,
                          primaryIoDevice, IoScope::allInterfaces);
            range.prepare(work, snapshot.hardware, snapshot.end, first, last, Resource::network, primaryIoDevice,
                          IoScope::allInterfaces);
            if (point.observed() != last - window->begin || range.observed() != last - first)
                return false;
            for (auto& endpoint : endpoints)
                if (!endpoint.inspect(work, *window, hover, point, range))
                    return false;
        }
        std::printf(" %lld", stamp());
        // Keep physical adapters separate. Slot identity must remain stable.
        for (std::size_t slot = 0; slot < current.size(); ++slot) {
            if (!sources.interfaces[slot])
                continue;
            const auto& value = current[slot];
            // An unconnected physical port need not participate. Once a port is
            // in the baseline, any disappearance or rebinding invalidates the run.
            if (links && !step && !value) {
                sources.interfaces.reset(slot);
                continue;
            }
            const auto& prior = step ? previous[slot] : current[slot];
            if (!value || !prior || value->identity != prior->identity || value->read < prior->read ||
                value->written < prior->written)
                return false;
            std::printf(" %zu", slot);
            if (links)
                std::printf(" %llu", value->identity);
            std::printf(" %llu %llu", value->read - prior->read, value->written - prior->written);
        }
        std::putchar('\n');
        std::fflush(stdout);
        previous = current;
    }
    return true;
}

// The companion drives two independent jobs with three endpoints each. Report
// the published history, never sample the sockets from this process.
bool bursts(char** roles, Milliseconds exitPeriod = {}) {
    const bool exiting = exitPeriod.count() != 0;
    std::array<ProcessReference, 8> references;
    std::array<NetworkFrame, 2> saved;
    DeviceNames names;
    IoSampler io(names);
    TrackingSources sources;
    for (std::size_t i = 0; i < names.interfaces.size(); ++i)
        if (names.interfaces[i].kind == DeviceKind::interface)
            sources.interfaces.set(i);
    IoCounters disks, current, previous;
    auto starting =
        Recorder::start(true, {}, {}, exitPeriod != 500ms, [](const ProcessCoverage&) { beforeNetwork = stamp(); });
    if (!starting)
        return false;
    auto& recorder = **starting;
    WorkloadHistory work;
    CpuSnapshot snapshot;
    HoverContributors hover;
    WorkloadRanking ranking;
    std::array<SubjectRef, 8> subjects;
    Milliseconds last{-1};
    for (unsigned step = 0; step <= (exiting ? 2u : 20u); ++step) {
        const auto* window = nextWindow(recorder, snapshot, work, last);
        const auto published = stamp();
        const auto lowerBound = beforeNetwork.load();
        if (!window || lowerBound >= published)
            return false;
        last = window->end;
        io.read(sources, disks, current);
        if (!step) {
            if (!resolve(work, roles, subjects))
                return false;
            if (exiting)
                for (std::size_t i = 0; i < subjects.size(); ++i)
                    if (i % 4 && !references[i].open(work.metadata(subjects[i].slot).process))
                        return false;
            std::printf("%lld\n", stamp());
        } else {
            std::uint64_t received{}, sent{};
            unsigned adapters{};
            for (std::size_t i = 0; i < current.size(); ++i) {
                if (!previous[i] && !current[i])
                    continue;
                if (!previous[i] || !current[i] || previous[i]->identity != current[i]->identity ||
                    current[i]->read < previous[i]->read || current[i]->written < previous[i]->written)
                    return false;
                received += current[i]->read - previous[i]->read;
                sent += current[i]->written - previous[i]->written;
                ++adapters;
            }
            const auto& jobs = hover.prepareNetwork(work, *window);
            const auto active = ((step - 1) % 2) * 4;
            const auto job = subjects[active];
            if (!jobs.count || jobs.ranked[0].subject != job ||
                hover.busiestMember(job.slot) != subjects[active + 1].slot)
                return false;
            if (exiting) {
                if (window->exited < 3 || !jobs.partial || hover.tiedForBusiest(job.slot))
                    return false;
                saved[step - 1] = *window;
                const auto live = work.frame(work.frameCount() - 1).liveSamples();
                for (auto i = active + 1; i < active + 4; ++i)
                    if (!work.contains(subjects[i]) || !references[i].read() ||
                        std::ranges::contains(live, subjects[i].slot, &WorkSample::subject))
                        return false;
                ranking.prepare(work, snapshot.hardware, snapshot.end, window->begin, window->begin, Resource::network,
                                primaryIoDevice, IoScope::allInterfaces);
                if (ranking.rows().empty() || ranking.rows().front().subject != job || !ranking.partial() ||
                    ranking.busiestMember(job.slot) != subjects[active + 1].slot || ranking.tiedForBusiest(job.slot))
                    return false;
            }
            ranking.prepare(work, snapshot.hardware, snapshot.end, window->begin, window->end, Resource::network,
                            primaryIoDevice, IoScope::allInterfaces);
            if (ranking.rows().empty() || ranking.rows().front().subject != job ||
                ranking.busiestMember(job.slot) != subjects[active + 1].slot || ranking.tiedForBusiest(job.slot))
                return false;
            std::array<NetworkCounters, 8> measured{};
            const auto seconds = (window->end - window->begin).count() / 1000.;
            for (auto part : work.charges(*window))
                for (const auto& charge : part)
                    for (unsigned i = 0; i < subjects.size(); ++i)
                        if (charge.subject == subjects[i].slot)
                            measured[i] = {static_cast<std::uint64_t>(std::llround(charge.received * seconds)),
                                           static_cast<std::uint64_t>(std::llround(charge.sent * seconds))};
            std::printf("%lld %lld %lld %lld %u %u %u %u %llu %llu %lld", lowerBound, published, window->begin.count(),
                        window->end.count(), window->measured, window->denied, window->missing, adapters, received,
                        sent, std::llround(ranking.rows().front().amount));
            for (auto row : measured)
                std::printf(" %llu %llu", row.received, row.sent);
            if (exiting) {
                std::printf(" %u %lld", window->exited, stamp());
                for (auto i = active + 1; i < active + 4; ++i)
                    std::printf(" %llu %llu", references[i].observed.received, references[i].observed.sent);
            }
            std::putchar('\n');
        }
        std::fflush(stdout);
        previous = current;
    }
    if (exiting) {
        Sleep(550);
        WorkloadHistory reopened;
        if (!recorder.readLatest(snapshot, true, &reopened))
            return false;
        for (unsigned j = 0; j < saved.size(); ++j) {
            const auto* frame = reopened.network().at(saved[j].begin);
            const auto job = subjects[4 * j];
            if (!frame || *frame != saved[j] || !reopened.contains(job))
                return false;
            const auto& jobs = hover.prepareNetwork(reopened, *frame);
            if (!jobs.count || jobs.ranked.front().subject != job ||
                hover.busiestMember(job.slot) != subjects[4 * j + 1].slot)
                return false;
        }
        // A post-exit counter may continue to change. The historical
        // interval must retain its originally observed bytes.
        for (const auto& frame : saved) {
            const auto prior = work.charges(frame), after = reopened.charges(frame);
            if (!std::ranges::equal(prior | std::views::join, after | std::views::join,
                                    [](const auto& a, const auto& b) {
                                        return a.subject == b.subject && a.received == b.received && a.sent == b.sent;
                                    }))
                return false;
        }
        std::printf("%lld", stamp());
        for (auto& reference : references)
            if (reference.handle) {
                if (!reference.read())
                    return false;
                std::printf(" %llu %llu", reference.observed.received, reference.observed.sent);
            }
        std::putchar('\n');
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 7 && (std::string_view(argv[1]) == "--transport" || std::string_view(argv[1]) == "--links")) {
        const std::string_view ms = argv[2];
        if (ms == "100" || ms == "500")
            return transport(argv + 3, ms == "100" ? 100ms : 500ms, std::string_view(argv[1]) == "--links") ? 0 : 1;
    }
    if (argc == 10 && std::string_view(argv[1]) == "--bursts")
        return bursts(argv + 2) ? 0 : 1;
    if (argc == 11 && std::string_view(argv[1]) == "--exits") {
        const std::string_view ms = argv[2];
        if (ms == "100" || ms == "500")
            return bursts(argv + 3, ms == "100" ? 100ms : 500ms) ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--self-test")
        return selfTest() ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "--measure") {
        const std::string_view ms = argv[2];
        if (ms == "100" || ms == "500")
            return measure(ms == "100" ? 100ms : 500ms) ? 0 : 1;
    }
    std::fputs(
        "Use --self-test, --measure 100|500 or the windowsNetwork.py, windowsTcp.py and windowsLinks.py controllers.\n",
        stderr);
    return 2;
}
