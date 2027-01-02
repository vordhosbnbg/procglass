#pragma once
#include "app/ContributorTooltip.hpp"
#include "collect/CpuCapture.hpp"
#include "collect/windows/Recorder.hpp"
#include <charconv>
#include <cmath>
#include <cstdio>

// Native opt-in test driven by windowsHistory.py. Observe the actual desktop's
// publication, including its pinned time, without polling a second recorder.
namespace inspection {
using namespace procglass;
using namespace std::chrono_literals;
struct Job {
    enum Role { root, pulse, hub, gpu };
    std::array<unsigned, 4> pids{};
    std::array<SubjectRef, 4> refs{};
    bool resolve(const WorkloadHistory& work, const WorkFrame& frame) {
        for (auto& row : frame.liveSamples()) {
            const auto& m = work.metadata(row.subject);
            for (unsigned i = 0; i < refs.size(); ++i)
                if (m.process.pid == pids[i])
                    refs[i] = m.ref;
        }
        for (const auto ref : refs)
            if (!work.contains(ref) || work.metadata(ref.slot).lane != refs[root].slot)
                return false;
        return true;
    }
};
inline std::array<Job, 2> jobs;
inline bool setJobs(char** args) {
    for (auto& job : jobs)
        for (auto& pid : job.pids) {
            const std::string_view arg = *args++;
            const auto* end = arg.data() + arg.size();
            const auto parsed = std::from_chars(arg.data(), end, pid);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !pid)
                return false;
        }
    return true;
}

struct Trigger {
    Milliseconds scan, network;
};
// One baseline and up to five minutes at 100 ms. Never overwrite an
// earlier trigger if the desktop misses a notification.
inline std::array<Trigger, 3001> triggers;
inline int count{};
inline bool hidden{}, checked{}, passed{}, continuous{}, stopped{};
inline Milliseconds firstDue{}, lastDue{}, step{};

inline void startTrayTrial(bool quick, bool fast) {
    continuous = true;
    firstDue = quick ? 2s : 10s;
    lastDue = quick ? 10s : 310s;
    step = windows::Recorder::processPeriod(fast);
}

// The desktop intentionally skips workload copies in the tray. Borrow just
// the two latest endpoints, then release the recorder lock before pipe I/O.
inline bool issue(windows::Recorder& recorder, std::uint64_t, bool visible, bool renderer) {
    if (stopped)
        return true;
    windows::RecorderDeadlines deadlines;
    Trigger t{};
    recorder.inspectWorkloads(
        &t,
        [](void* context, const WorkloadHistory& work) {
            if (!work.frameCount())
                return;
            const auto& latest = work.frame(work.frameCount() - 1);
            if (!count)
                for (auto& job : jobs)
                    if (!job.resolve(work, latest))
                        return;
            const auto parts = work.network().intervals();
            const auto tail = parts[1].empty() ? parts[0] : parts[1];
            if (!tail.empty())
                *static_cast<Trigger*>(context) = {latest.end, tail.back().end};
        },
        &deadlines);
    const auto due = deadlines.processes;
    if (due < firstDue + count * step)
        return true;
    const auto fail = [&] {
        std::fprintf(stderr, "Missing desktop observation at %lld ms, received %lld ms\n",
                     (firstDue + count * step).count(), due.count());
        std::puts("exit");
        std::fflush(stdout);
        return false;
    };
    if (due != firstDue + count * step || count >= static_cast<int>(triggers.size()) || t.scan < due ||
        t.network < due || (!visible && renderer))
        return fail();
    triggers[count] = t;
    stopped = due == lastDue;
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    const auto ready = recorder.elapsed();
    std::printf("%s %d %lld %lld %lld %lld %lld %d\n", stopped ? "exit" : "burst", count++, t.scan.count(),
                t.network.count(), qpc.QuadPart, due.count(), ready.count(), !visible);
    std::fflush(stdout);
    return true;
}

inline int index(Milliseconds at, bool network = false) {
    for (int i = 0; i < count; ++i)
        if ((network ? triggers[i].network : triggers[i].scan) == at)
            return i;
    return -1;
}

struct Result {
    bool time{}, cycles{}, hasCycles{}, ram{}, disk{}, network{};
    int vramTrigger{-1};
    double vramLead{};
    double activeSeconds{}, idleSeconds{};
    bool workerTie{};

    bool strict() const {
        return time && (!hasCycles || cycles) && ram && disk && network && vramLead == 64 * 1024 * 1024;
    }
};

struct Inspector {
    HoverContributors hover;
    WorkloadRanking ranking;
    Result verify(const CpuSnapshot& snapshot, const WorkloadHistory& work, Milliseconds time, bool verbose) {
        Result result;
        const auto* scan = work.at(time);
        const auto* net = work.network().at(time);
        if (!scan || !net || !snapshot.hardware.at(time))
            return result;
        const auto n = index(scan->begin);
        const auto k = index(net->begin, true);
        if (n < 1 || k < 0)
            return result;
        const TimeRange range{snapshot.end - CpuSnapshot::retention, snapshot.end};
        const auto check = [&](Resource resource, CpuMetric cpu = CpuMetric::time) {
            const auto cycles = cpu == CpuMetric::cycles;
            const bool network = resource == Resource::network, disk = resource == Resource::disk;
            const auto trigger = network ? k : resource == Resource::memory ? n - 1 : n;
            const auto& job = jobs[trigger % 2];
            const auto root = job.refs[Job::root];
            const auto member = job.refs[network ? Job::hub : Job::pulse];
            const auto io = network ? IoScope::allInterfaces : disk ? IoScope::allDisks : IoScope::device;
            const auto begin = network ? net->begin : scan->begin, end = network ? net->end : scan->end;
            const auto obs = hoveredContributors(&work, {.resource = resource, .cpu = cpu}, time, range, true, hover);
            if (!obs.highlight || (network ? obs.network != net : obs.scan != scan) || obs.allDisks != disk)
                return false;
            const auto& list = network ? hover.prepareNetwork(work, *net)
                                       : hover.prepare(work, *scan, {.resource = resource, .io = io, .cpu = cpu});
            const auto hovered = hover.busiestMember(root.slot);
            bool match = list.measured && hovered == member.slot && !hover.tiedForBusiest(root.slot);
            if (resource == Resource::cpu && !cycles) {
                double pulse{}, peer{};
                unsigned peerPid{};
                for (const auto& row : scan->samples) {
                    const auto& meta = work.metadata(row.subject);
                    if (meta.lane != root.slot || !std::isfinite(row.cpuCores))
                        continue;
                    const double ms = row.cpuCores * (end - begin).count();
                    if (row.subject == member.slot)
                        pulse = ms;
                    else if (ms > peer) {
                        peer = ms;
                        peerPid = meta.process.pid;
                    }
                }
                result.workerTie = pulse == peer;
                if (verbose)
                    std::printf("trigger=%d pulse_ms=%.3f other_worker_ms=%.3f other_pid=%u\n", trigger, pulse, peer,
                                peerPid);
                match &= pulse > peer;
            }
            // A separate application can legitimately lead the machine. Compare
            // these two known jobs and verify each winner's actual worker.
            for (bool point : {true, false}) {
                ranking.prepare(work, snapshot.hardware, snapshot.end, point ? time : begin, point ? time : end,
                                resource, primaryIoDevice, io, cpu);
                const auto rows = ranking.rows();
                const auto amount = [&](SubjectRef subject) {
                    const auto row = std::ranges::find(rows, subject, &Contribution::subject);
                    return row != rows.end() ? row->amount : 0.;
                };
                const auto active = amount(root);
                const auto idle = amount(jobs[1 - trigger % 2].refs[Job::root]);
                const auto leader = ranking.busiestMember(root.slot);
                match &= active > idle && leader == member.slot && ranking.observed() == end - begin &&
                         !ranking.tiedForBusiest(root.slot);
                if (point && resource == Resource::cpu && !cycles) {
                    result.activeSeconds = active;
                    result.idleSeconds = idle;
                }
                if (verbose && point && (resource == Resource::cpu || !match)) {
                    const auto pid = [&](SubjectSlot slot) {
                        return slot == noSubject ? 0u : work.metadata(slot).process.pid;
                    };
                    std::printf("trigger=%d active=%.6f idle=%.6f hovered=%u selected=%u observed_ms=%lld\n", trigger,
                                active, idle, pid(hovered), pid(leader), ranking.observed().count());
                }
                if (network || disk) {
                    const auto amounts = ranking.memberIo(member.slot);
                    const double factor = point ? (end - begin).count() / 1000. : 1.;
                    const auto bytes = network ? 128 * 1024 : 256 * 1024;
                    const bool output = trigger % 4 < 2;
                    match &= std::abs(amounts.input * factor - (output ? 0 : bytes)) < 1. &&
                             std::abs(amounts.output * factor - (output ? bytes : 0)) < 1.;
                }
            }
            if (verbose)
                std::printf("pin=%lld stream=%s trigger=%d job=%u worker=%u point_hover_range=%d\n", time.count(),
                            network                     ? "TCP"
                            : disk                      ? "disk"
                            : cycles                    ? "cycles"
                            : resource == Resource::cpu ? "CPU"
                                                        : "RAM",
                            trigger, job.pids[Job::root], job.pids[network ? Job::hub : Job::pulse], match);
            return match;
        };
        result.time = check(Resource::cpu);
        result.ram = check(Resource::memory);
        result.disk = check(Resource::disk);
        result.network = check(Resource::network);
        result.hasCycles = std::ranges::any_of(
            scan->samples, [scan](const auto& sample) { return sample.cpuCycles(scan->coverage.source).has_value(); });
        if (result.hasCycles)
            result.cycles = check(Resource::cpu, CpuMetric::cycles);
        const ContributorScope scope{.resource = Resource::vram, .device = 0};
        const auto* client = selectedClients(work, scope, snapshot.hardware, {time, time});
        if (!client || !client->available ||
            hoveredContributors(&work, scope, time, range, true, hover).device != client)
            return result;
        const auto stamp = std::chrono::floor<Milliseconds>(client->begin);
        const auto* at = work.at(stamp);
        const auto v = at ? index(at->begin) - 1 : -1;
        if (v < 0 || selectedClients(work, scope, snapshot.hardware, {stamp, stamp + 1ms}) != client)
            return result;
        std::array<double, 2> bytes{};
        for (auto part : work.clients(Resource::vram, 0, *client))
            for (const auto& row : part)
                for (unsigned j = 0; j < 2; ++j)
                    if (row.subject == jobs[j].refs[Job::gpu].slot)
                        bytes[j] = row.amount;
        if (bytes[0] <= 0 || bytes[1] <= 0)
            return result;
        result.vramTrigger = v;
        result.vramLead = bytes[v % 2] - bytes[1 - v % 2];
        if (verbose)
            std::printf("pin=%lld stream=VRAM trigger=%d worker=%u delta=%.0f\n", time.count(), v,
                        jobs[v % 2].pids[Job::gpu], result.vramLead);
        return result;
    }

    bool retained(const CpuSnapshot& snapshot, const WorkloadHistory& work) {
        // The first trigger has no preceding memory action. In a continuous
        // trial the last publication only bounds the final command.
        const auto oldest = std::max(snapshot.end, work.frame(work.frameCount() - 1).end) - CpuSnapshot::retention;
        int expired{}, intervals{}, matched{}, exact{};
        for (int n = 1; n + 1 < count; ++n) {
            const auto start = triggers[n], next = triggers[n + 1];
            if (std::min(start.scan, start.network) < oldest) {
                ++expired;
                continue;
            }
            ++intervals;
            const auto begin = std::max(start.scan, start.network);
            const auto end = std::min(next.scan, next.network);
            const auto at = begin + (end - begin) / 2;
            const auto* scan = work.at(at);
            const auto* net = work.network().at(at);
            // Never compare a later scan after a missed publication against
            // the action issued to the worker in an earlier interval.
            const bool aligned = begin < end && scan && net && scan->begin == start.scan && scan->end == next.scan &&
                                 net->begin == start.network && net->end == next.network;
            const auto r = aligned ? verify(snapshot, work, at, false) : Result{};
            const bool memory = r.vramTrigger == n - 1 && r.vramLead > 0;
            const bool identified = (r.hasCycles ? r.cycles : r.time) && r.ram && r.disk && r.network && memory;
            matched += identified;
            exact += r.strict() && memory;
            std::printf("retained=%d at_ms=%lld aligned=%d cpu=%d active_s=%.7f idle_s=%.7f worker_tie=%d cycles=%d "
                        "ram=%d disk=%d tcp=%d vram_trigger=%d vram_lead=%.0f identified=%d\n",
                        n, at.count(), aligned, r.time, r.activeSeconds, r.idleSeconds, r.workerTie,
                        r.hasCycles ? static_cast<int>(r.cycles) : -1, r.ram, r.disk, r.network, r.vramTrigger,
                        r.vramLead, identified);
        }
        std::printf("reopened=%d expired=%d unpaired=%d inspected=%d identified=%d exact=%d oldest_ms=%lld\n",
                    count - int(continuous), expired, 2 - int(continuous), intervals, matched, exact, oldest.count());
        return intervals > 0 && matched == intervals;
    }
};

inline void observe(const CpuSnapshot& snapshot, const WorkloadHistory& work, const TimelineView& view, bool visible) {
    if (!visible) {
        if (continuous) {
            hidden = true;
        } else if (!hidden) {
            hidden = true;
            std::puts("exit");
            std::fflush(stdout);
        }
        return;
    }
    if (checked || !work.frameCount())
        return;
    const auto& latest = work.frame(work.frameCount() - 1);
    if (hidden) {
        // Allow the desktop's first new process publication after opening.
        if (!count || (continuous && !stopped) || latest.end <= triggers[count - 1].scan)
            return;
        checked = true;
        const auto pin = view.selection();
        if (!pin || pin->begin != pin->end)
            return;
        for (const auto& job : jobs)
            for (const auto ref : job.refs)
                if (!work.contains(ref) || std::ranges::find(latest.liveSamples(), ref.slot, &WorkSample::subject) !=
                                               latest.liveSamples().end())
                    return;
        const auto i = work.firstEndingAfter(pin->begin);
        if (!i || i + 1 >= work.frameCount())
            return;
        const auto middle = [&](auto n) {
            const auto& frame = work.frame(n);
            return frame.begin + (frame.end - frame.begin) / 2;
        };
        Inspector inspector;
        passed = inspector.verify(snapshot, work, pin->begin, true).strict();
        passed &= inspector.verify(snapshot, work, middle(i - 1), true).strict();
        passed &= inspector.verify(snapshot, work, middle(i + 1), true).strict();
        passed &= inspector.retained(snapshot, work);
        return;
    }
    if (continuous || count == static_cast<int>(triggers.size()) || (count && triggers[count - 1].scan == latest.end))
        return;
    if (!count)
        for (auto& job : jobs)
            if (!job.resolve(work, latest))
                return;
    const auto parts = work.network().intervals();
    const auto tail = parts[1].empty() ? parts[0] : parts[1];
    if (tail.empty())
        return;
    triggers[count] = {latest.end, tail.back().end};
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    std::printf("burst %d %lld %lld %lld\n", count++, latest.end.count(), tail.back().end.count(), qpc.QuadPart);
    std::fflush(stdout);
}
} // namespace inspection
