// Opt-in companion to windowsHistory.py. The recorder and the workers use
// separate processes. QPC orders their logs without assuming synchronized starts.
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/Recorder.hpp"
#include "core/WorkloadRanking.hpp"
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <realtimeapiset.h>

int runGpuWorker();

namespace {
using namespace procglass;
using namespace std::chrono_literals;
LONGLONG stamp() {
    LARGE_INTEGER ticks{};
    QueryPerformanceCounter(&ticks);
    return ticks.QuadPart;
}
unsigned number(std::string_view text) {
    unsigned result{};
    auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end ? result : 0;
}
struct Release {
    void operator()(void* p) const noexcept {
        VirtualFree(p, 0, MEM_RELEASE);
    }
};
using Pages = std::unique_ptr<void, Release>;
Pages allocate(std::size_t n) {
    return Pages{VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)};
}
long long cpuTime(HANDLE process = GetCurrentProcess()) {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process, &creation, &exit, &kernel, &user))
        return -1;
    const auto ticks = [](FILETIME t) { return (std::uint64_t{t.dwHighDateTime} << 32) | t.dwLowDateTime; };
    return static_cast<long long>(ticks(kernel) + ticks(user));
}
int pulse() {
    wchar_t temp[MAX_PATH]{}, name[MAX_PATH]{};
    const auto length = GetTempPathW(MAX_PATH, temp);
    if (!length || length >= MAX_PATH ||
        std::swprintf(name, MAX_PATH, L"%lsprocglass-%lu-%llu.tmp", temp, GetCurrentProcessId(), GetTickCount64()) < 0)
        return 2;
    auto file = windows::detail::ownHandle(
        CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                    FILE_FLAG_NO_BUFFERING | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_WRITE_THROUGH, nullptr));
    constexpr DWORD bytes = 256 * 1024;
    auto block = allocate(bytes);
    DWORD actual{};
    if (!file || !block)
        return 2;
    std::memset(block.get(), 37, bytes);
    if (!WriteFile(file.get(), block.get(), bytes, &actual, nullptr) || actual != bytes)
        return 2;
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    Pages working;
    std::printf("%lu\n", GetCurrentProcessId());
    std::fflush(stdout);
    char line[32];
    while (std::fgets(line, sizeof(line), stdin)) {
        const auto start = stamp();
        const auto before = cpuTime();
        working.reset();
        if (line[0] != 'i') {
            constexpr auto size = 48 * 1024 * 1024;
            working = allocate(size);
            if (!working || !SetFilePointerEx(file.get(), {}, nullptr, FILE_BEGIN))
                return 3;
            std::memset(working.get(), 99, size);
            const auto ok = line[0] == 'r' ? ReadFile(file.get(), block.get(), bytes, &actual, nullptr)
                                           : WriteFile(file.get(), block.get(), bytes, &actual, nullptr);
            if (!ok || actual != bytes || static_cast<unsigned char*>(block.get())[0] != 37)
                return 3;
            const auto duration = std::strstr(line, "-64") ? 64 : 32;
            while (stamp() - start < hz.QuadPart * duration / 1000)
                YieldProcessor();
        }
        const auto after = cpuTime();
        if (before < 0 || after < before)
            return 3;
        std::printf("%lld %lld %lld\n", start, stamp(), after - before);
        std::fflush(stdout);
    }
    return 0;
}

struct Job {
    SubjectRef root, pulse, hub, gpu;
    windows::detail::NativeHandle reference;
    long long cycles() const {
        ULONG64 value{};
        return QueryProcessCycleTime(reference.get(), &value) ? static_cast<long long>(value) : -1;
    }
    bool resolve(const WorkloadHistory& work, const WorkFrame& frame, char** args) {
        const auto find = [&](unsigned pid) {
            for (const auto& row : frame.liveSamples()) {
                const auto& m = work.metadata(row.subject);
                if (m.process.pid == pid)
                    return m.ref;
            }
            return SubjectRef{};
        };
        root = find(number(args[0]));
        pulse = find(number(args[1]));
        hub = find(number(args[2]));
        gpu = find(number(args[3]));
        for (auto ref : {root, pulse, hub, gpu})
            if (!work.contains(ref) || work.metadata(ref.slot).lane != root.slot)
                return false;
        const auto key = work.metadata(pulse.slot).process;
        reference = windows::detail::ownHandle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, key.pid));
        FILETIME created{}, exited{}, kernel{}, user{};
        return reference && GetProcessTimes(reference.get(), &created, &exited, &kernel, &user) &&
               ((std::uint64_t{created.dwHighDateTime} << 32) | created.dwLowDateTime) == key.started;
    }
};
struct Inspection {
    CpuSnapshot snapshot;
    WorkloadHistory work;
    windows::RecorderDeadlines due;
    Milliseconds busyThrough{};
    HoverContributors hover;
    WorkloadRanking point, range;
    void selectCycles(const WorkFrame& scan, Milliseconds begin) {
        const auto rank = [&](WorkloadRanking& ranking, Milliseconds end) {
            ranking.prepare(work, snapshot.hardware, snapshot.end, begin, end, Resource::cpu, primaryIoDevice,
                            IoScope::device, CpuMetric::cycles);
        };
        rank(point, begin);
        rank(range, scan.end);
    }
    static double amountFor(const WorkloadRanking& ranking, SubjectRef root) {
        const auto rows = ranking.rows();
        const auto row = std::ranges::find(rows, root, &Contribution::subject);
        return row == rows.end() ? 0. : row->amount;
    }
    // Compare the two fixture jobs even when unrelated machine activity leads the top three.
    // A bit requires a unique job in point and range rankings and a matching worker
    // in both selections and hover, even for a job outside the displayed rows.
    std::array<unsigned, 2> selections(const std::array<Job, 2>& jobs, const WorkFrame& scan, const NetworkFrame* net) {
        std::array<unsigned, 2> result{};
        const auto inspect = [&](Resource resource, IoScope io, unsigned bit) {
            const bool network = resource == Resource::network;
            const auto begin = network ? net->begin : scan.begin;
            const auto end = network ? net->end : scan.end;
            if (begin >= end)
                return;
            const auto& list = network ? hover.prepareNetwork(work, *net)
                                       : hover.prepare(work, scan, {.resource = resource, .io = io});
            if (!list.measured)
                return;
            point.prepare(work, snapshot.hardware, snapshot.end, begin, begin, resource, primaryIoDevice, io);
            range.prepare(work, snapshot.hardware, snapshot.end, begin, end, resource, primaryIoDevice, io);
            if (point.observed() != end - begin || range.observed() != end - begin)
                return;
            for (unsigned i = 0; i < jobs.size(); ++i) {
                const auto root = jobs[i].root;
                const auto other = jobs[1 - i].root;
                const auto worker = network ? jobs[i].hub : jobs[i].pulse;
                const auto wins = [&](const WorkloadRanking& selected) {
                    return amountFor(selected, root) > amountFor(selected, other) &&
                           selected.busiestMember(root.slot) == worker.slot && !selected.tiedForBusiest(root.slot);
                };
                if (wins(point) && wins(range) && hover.busiestMember(root.slot) == worker.slot &&
                    !hover.tiedForBusiest(root.slot))
                    result[i] |= bit;
            }
        };
        inspect(Resource::cpu, IoScope::device, 1);
        inspect(Resource::memory, IoScope::device, 2);
        inspect(Resource::disk, IoScope::allDisks, 4);
        if (net)
            inspect(Resource::network, IoScope::allInterfaces, 8);
        return result;
    }
    const WorkFrame& frame() const {
        return work.frame(work.frameCount() - 1);
    }
    bool read(windows::Recorder& recorder) {
        return WaitForSingleObject(recorder.notification(), 3000) == WAIT_OBJECT_0 &&
               recorder.readLatest(snapshot, true, &work, false, &due);
    }
    void report(const std::array<Job, 2>& jobs, Milliseconds ready, LONGLONG qpc) {
        const auto& scan = frame();
        const auto* hw = snapshot.hardware.at(snapshot.end - 1ms);
        const auto* busy = snapshot.hardware.latestBusy(0);
        const auto parts = work.network().intervals();
        const auto tail = parts[1].empty() ? parts[0] : parts[1];
        const auto* net = tail.empty() ? nullptr : &tail.back();
        const auto* vram = work.deviceObservation(Resource::vram, 0, ready).reading;
        const auto* gpu = work.deviceObservation(Resource::gpu, 0, ready).reading;
        const auto mask = [&] {
            unsigned bits{};
            if (hw) {
                unsigned bit = 1;
                for (auto metric : {Metric::cpu, Metric::usedRam, Metric::diskRead, Metric::receive}) {
                    if (std::isfinite(hw->measured[metric]))
                        bits |= bit;
                    bit *= 2;
                }
                if (std::isfinite(snapshot.hardware.valueAt(Metric::vramUsed, hw->begin, 0)))
                    bits |= 16;
            }
            return bits;
        };
        std::printf(
            "%lld %lld %lld %lld %lld %lld %u %lld %lld %u %u %u %lld %lld %u %u %u %u %u %lld %u %u %lld %lld %u %u "
            "%lld %lld",
            due.hardware.count(), due.processes.count(), ready.count(), qpc, hw ? hw->begin.count() : -1LL,
            snapshot.end.count(), mask(), scan.begin.count(), scan.end.count(), scan.coverage.missedProcesses,
            scan.coverage.missingTaskMemory, scan.coverage.missingTaskIo, net ? net->begin.count() : -1LL,
            net ? net->end.count() : -1LL, net ? net->measured : 0, net ? net->denied : 0, net ? net->missing : 0,
            net ? net->exited : 0, net ? net->omitted : 0, vram ? vram->begin.count() / 1000 : -1LL,
            vram && vram->available, vram ? vram->omitted : 0, gpu ? gpu->begin.count() / 1000 : -1LL,
            gpu ? gpu->end.count() / 1000 : -1LL, gpu && gpu->available, gpu ? gpu->omitted : 0,
            busy ? busy->begin.count() : -1LL, busy ? busy->end.count() : -1LL);
        const auto amount = [&](Resource resource, const DeviceWorkFrame* frame, SubjectRef ref) {
            if (frame && frame->available && work.contains(ref))
                for (auto values : work.clients(resource, 0, *frame))
                    for (const auto& client : values)
                        if (client.subject == ref.slot)
                            return client.amount;
            return -1.;
        };
        std::printf(" %u %u %u", scan.coverage.missingTaskCpu, scan.coverage.missingTaskCycles, scan.coverage.omitted);
        const auto selected = selections(jobs, scan, net);
        selectCycles(scan, scan.begin);
        for (unsigned i = 0; i < jobs.size(); ++i) {
            const auto& job = jobs[i];
            const auto pulse = std::ranges::find(scan.liveSamples(), job.pulse.slot, &WorkSample::subject);
            const auto measured = pulse != scan.liveSamples().end() && work.contains(job.pulse);
            const auto seconds = (scan.end - scan.begin).count() / 1000.;
            const auto networkSeconds = net ? (net->end - net->begin).count() / 1000. : 0.;
            double received{}, sent{};
            if (net && work.contains(job.hub))
                for (auto part : work.charges(*net))
                    for (const auto& charge : part)
                        if (charge.subject == job.hub.slot) {
                            received = charge.received * networkSeconds;
                            sent = charge.sent * networkSeconds;
                        }
            double jobTicks{}, peerTicks{};
            for (const auto& member : scan.samples)
                if (work.metadata(member.subject).lane == job.root.slot && std::isfinite(member.cpuCores)) {
                    const auto ticks = member.cpuCores * seconds * 10000000;
                    jobTicks += ticks;
                    if (member.subject != job.pulse.slot)
                        peerTicks = std::max(peerTicks, ticks);
                }
            unsigned leaders{};
            const auto winner = [&](const ContributorList& list, SubjectRef worker) {
                return list.count && list.ranked[0].subject == job.root &&
                       hover.busiestMember(job.root.slot) == worker.slot;
            };
            if (winner(hover.prepare(work, scan, {Resource::cpu}), job.pulse))
                leaders |= 1;
            if (winner(hover.prepare(work, scan, {Resource::memory}), job.pulse))
                leaders |= 2;
            if (winner(hover.prepare(work, scan, {.resource = Resource::disk, .io = IoScope::allDisks}), job.pulse))
                leaders |= 4;
            if (net && winner(hover.prepareNetwork(work, *net), job.hub))
                leaders |= 8;
            const auto& cycles = hover.prepare(work, scan, {.resource = Resource::cpu, .cpu = CpuMetric::cycles});
            const auto leader = [&](const WorkloadRanking& ranking) {
                return ranking.busiestMember(job.root.slot) == job.pulse.slot && !ranking.tiedForBusiest(job.root.slot);
            };
            if (winner(cycles, job.pulse) && !hover.tiedForBusiest(job.root.slot))
                leaders |= 16;
            if (cycles.measured && hover.busiestMember(job.root.slot) == job.pulse.slot &&
                !hover.tiedForBusiest(job.root.slot) && leader(point) && leader(range) &&
                amountFor(point, job.root) == amountFor(range, job.root))
                leaders |= 32;
            const auto delta = measured ? pulse->cpuCycles(scan.coverage.source) : std::nullopt;
            std::printf(" %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.5f %u %lld %lld %.0f %u %lld %u %.0f %.0f",
                        measured ? pulse->cpuCores * seconds * 10000000 : -1., measured ? pulse->residentBytes : -1.,
                        measured ? pulse->readRate * seconds : -1., measured ? pulse->writeRate * seconds : -1.,
                        received, sent, amount(Resource::vram, vram, job.gpu), amount(Resource::gpu, gpu, job.gpu),
                        leaders, delta ? static_cast<long long>(*delta) : -1LL, job.cycles(),
                        amountFor(point, job.root), cycles.partial, cpuTime(job.reference.get()), selected[i], jobTicks,
                        peerTicks);
        }
        // Latest alone loses earlier driver windows in the same publication.
        // Emit each new interval once, at the time the reader received it.
        std::fputs(" [", stdout);
        if (busy && busy->end > busyThrough) {
            snapshot.hardware.forMetric(Metric::gpuBusy, 0, [&](const auto& ring) {
                bool comma = false;
                for (auto part : ring.intervals(busyThrough, busy->end))
                    for (const auto& window : part) {
                        std::printf("%s[%lld,%lld,%.0f]", comma ? "," : "", window.begin.count(), window.end.count(),
                                    100 * window.value(Metric::gpuBusy, 0));
                        comma = true;
                    }
            });
            busyThrough = busy->end;
        }
        std::puts("]");
        std::fflush(stdout);
    }
};
bool record(unsigned period, unsigned seconds, char** pids) {
    if ((period != 100 && period != 500) || !seconds || seconds > 300)
        return false;
    auto start = windows::Recorder::start(true, {}, {}, period == 100);
    if (!start)
        return false;
    auto& recorder = **start;
    Inspection view;
    std::array<Job, 2> jobs;
    constexpr Milliseconds warmup = 10s;
    Milliseconds last{-1};
    for (;;) {
        if (!view.read(recorder))
            return false;
        const auto published = stamp();
        const auto ready = recorder.elapsed();
        const auto due = view.due.hardware;
        if (due < warmup || due == last)
            continue;
        if (!view.work.frameCount())
            return false;
        if (last.count() < 0)
            for (unsigned i = 0; i < jobs.size(); ++i)
                if (!jobs[i].resolve(view.work, view.frame(), pids + 4 * i))
                    return false;
        view.report(jobs, ready, published);
        last = due;
        // A 100 ms drain can miss the busy window crossing the last deadline.
        // Allow a 1,200 ms device window plus polling and clock deferral.
        if (due >= warmup + seconds * 1s + 1500ms)
            break;
    }
    for (auto& job : jobs)
        job.reference.reset();
    // Hold this reader while the jobs exit, then compare every surviving frame
    // against a fresh publication. Never use live process handles for the join.
    if (std::getchar() == EOF)
        return false;
    Inspection reopened;
    const auto until = recorder.elapsed() + Milliseconds{2 * period};
    while (recorder.elapsed() < until)
        if (!reopened.read(recorder))
            return false;
    if (!reopened.work.frameCount())
        return false;
    const auto same = [&](const ContributorList& a, const ContributorList& b) {
        if (a.count != b.count || a.measured != b.measured || a.partial != b.partial || a.omitted != b.omitted ||
            a.unresolved != b.unresolved)
            return false;
        for (unsigned i = 0; i < a.count; ++i) {
            const auto slot = a.ranked[i].subject.slot;
            if (a.ranked[i].subject != b.ranked[i].subject || a.ranked[i].amount != b.ranked[i].amount ||
                view.hover.busiestMember(slot) != reopened.hover.busiestMember(slot))
                return false;
        }
        return true;
    };
    const auto mismatch = [](const char* reason, Milliseconds time) {
        std::fprintf(stderr, "Changed %s at %lld ms after exit\n", reason, time.count());
        return false;
    };
    unsigned matched{}, vramRows{}, engineRows{}, lostVram{}, lostEngine{};
    for (std::size_t i = 0; i < view.work.frameCount(); ++i) {
        const auto& old = view.work.frame(i);
        if (old.end <= old.begin || old.end <= reopened.work.frame(0).begin)
            continue;
        const auto* current = reopened.work.at(old.end - 1ms);
        if (!current || current->id != old.id || current->samples.size() != old.samples.size())
            return mismatch("process frame", old.end);
        for (auto scope : {ContributorScope{Resource::cpu}, ContributorScope{Resource::memory},
                           ContributorScope{.resource = Resource::disk, .io = IoScope::allDisks}})
            if (!same(view.hover.prepare(view.work, old, scope),
                      reopened.hover.prepare(reopened.work, *current, scope)))
                return mismatch("process ranking", old.end);
        // The first retained scan can be clipped differently in the two readers.
        // Compare both on the surviving range, then compare the unscaled raw observations.
        view.selectCycles(old, current->begin);
        reopened.selectCycles(*current, current->begin);
        for (const auto& job : jobs) {
            const auto& a = view.range;
            const auto& b = reopened.range;
            if (Inspection::amountFor(a, job.root) != Inspection::amountFor(b, job.root) ||
                Inspection::amountFor(b, job.root) != Inspection::amountFor(reopened.point, job.root) ||
                a.busiestMember(job.root.slot) != b.busiestMember(job.root.slot) ||
                b.busiestMember(job.root.slot) != reopened.point.busiestMember(job.root.slot) ||
                a.tiedForBusiest(job.root.slot) != b.tiedForBusiest(job.root.slot) || a.partial() != b.partial())
                return mismatch("cycle ranking", old.end);
        }
        for (std::size_t j = 0; j < old.samples.size(); ++j)
            if (old.samples[j].subject != current->samples[j].subject ||
                old.samples[j].cpuCycles(old.coverage.source) !=
                    current->samples[j].cpuCycles(current->coverage.source))
                return mismatch("worker cycles", old.end);
        const auto at = old.end - 1ms;
        const auto* previousNet = view.work.network().at(at);
        const auto* currentNet = reopened.work.network().at(at);
        if (old.begin == current->begin && previousNet && currentNet && previousNet->begin == currentNet->begin &&
            view.selections(jobs, old, previousNet) != reopened.selections(jobs, *current, currentNet))
            return mismatch("controlled job and worker", old.end);
        if (const auto* net = previousNet) {
            const auto* after = reopened.work.network().at(at);
            if (!after || after->id != net->id ||
                !same(view.hover.prepareNetwork(view.work, *net), reopened.hover.prepareNetwork(reopened.work, *after)))
                return mismatch("network ranking", old.end);
        }
        for (auto resource : {Resource::vram, Resource::gpu}) {
            if (const auto* prior = view.work.deviceAt(resource, 0, current->begin, old.end)) {
                // An additional delayed observation may now overlap the
                // process interval. Recheck the exact original observation.
                const auto* after =
                    reopened.work.deviceAt(resource, 0, std::max(prior->begin, Microseconds{current->begin}),
                                           std::min(prior->end, Microseconds{old.end}));
                const ContributorScope scope{.resource = resource, .device = 0};
                auto& lost = resource == Resource::gpu ? lostEngine : lostVram;
                auto& checked = resource == Resource::gpu ? engineRows : vramRows;
                if (!after) {
                    if (checked)
                        return mismatch("interior client frame", old.end);
                    ++lost; // The bounded client ring can expire before the process ring.
                    continue;
                }
                if (after->id != prior->id || !same(view.hover.prepareDevice(view.work, *prior, scope),
                                                    reopened.hover.prepareDevice(reopened.work, *after, scope)))
                    return mismatch(resource == Resource::vram ? "VRAM ranking" : "engine ranking", old.end);
                ++checked;
            }
        }
        ++matched;
    }
    for (const auto& job : jobs)
        for (auto ref : {job.root, job.pulse, job.hub, job.gpu})
            if (!reopened.work.contains(ref) || reopened.work.metadata(ref.slot).lane != job.root.slot ||
                std::ranges::find(reopened.frame().liveSamples(), ref.slot, &WorkSample::subject) !=
                    reopened.frame().liveSamples().end())
                return mismatch("worker lifetime", reopened.frame().end);
    unsigned snapshots{}, values{}, peak{};
    Microseconds first{}, lastSnapshot{};
    for (auto* frame = view.work.deviceObservation(Resource::vram, 0, 0ms).next; frame;
         frame = view.work.deviceObservation(Resource::vram, 0, frame->begin).next) {
        if (!snapshots)
            first = frame->begin;
        ++snapshots;
        values += frame->count;
        peak = std::max(peak, frame->count);
        lastSnapshot = frame->begin;
    }
    std::printf("%u %zu %lld %lld %u %u %u %u %u %u %u %lld\n", matched, view.work.frameCount(),
                view.work.frame(0).begin.count(), view.frame().end.count(), vramRows, engineRows, lostVram, lostEngine,
                snapshots, values, peak, (lastSnapshot - first).count() / 1000);
    return matched != 0;
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--gpu")
        return runGpuWorker();
    if (argc == 2 && std::string_view(argv[1]) == "--pulse")
        return pulse();
    if (argc == 12 && std::string_view(argv[1]) == "--record")
        return record(number(argv[2]), number(argv[3]), argv + 4) ? 0 : 1;
    return 2;
}
