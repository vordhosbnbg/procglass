#pragma once
#include "app/ContributorTooltip.hpp"
#include "collect/CpuCapture.hpp"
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
inline std::array<Trigger, 320> triggers;
inline int count{};
inline bool hidden{}, checked{}, passed{};

inline int index(Milliseconds at, bool network = false) {
    for (int i = 0; i < count; ++i)
        if ((network ? triggers[i].network : triggers[i].scan) == at)
            return i;
    return -1;
}

inline bool verify(const CpuSnapshot& snapshot, const WorkloadHistory& work, Milliseconds time) {
    const auto* scan = work.at(time);
    const auto* net = work.network().at(time);
    if (!scan || !net || !snapshot.hardware.at(time))
        return false;
    const auto n = index(scan->begin);
    const auto k = index(net->begin, true);
    if (n < 1 || k < 0)
        return false;
    const TimeRange range{snapshot.end - CpuSnapshot::retention, snapshot.end};
    HoverContributors hover;
    WorkloadRanking ranking;
    bool ok = true;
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
            std::printf("trigger=%d pulse_ms=%.3f other_worker_ms=%.3f other_pid=%u\n", trigger, pulse, peer, peerPid);
            match &= pulse > peer;
        }
        // A separate application can legitimately lead the machine. Compare
        // these two known jobs and verify each winner's actual worker.
        for (bool point : {true, false}) {
            ranking.prepare(work, snapshot.hardware, snapshot.end, point ? time : begin, point ? time : end, resource,
                            primaryIoDevice, io, cpu);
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
            if (point && (resource == Resource::cpu || !match)) {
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
        std::printf("pin=%lld stream=%s trigger=%d job=%u worker=%u point_hover_range=%d\n", time.count(),
                    network                     ? "TCP"
                    : disk                      ? "disk"
                    : cycles                    ? "cycles"
                    : resource == Resource::cpu ? "CPU"
                                                : "RAM",
                    trigger, job.pids[Job::root], job.pids[network ? Job::hub : Job::pulse], match);
        return match;
    };
    for (const auto resource : {Resource::cpu, Resource::memory, Resource::disk, Resource::network})
        ok &= check(resource);
    if (std::ranges::any_of(scan->samples, [](const auto& sample) { return sample.cpuCycles().has_value(); }))
        ok &= check(Resource::cpu, CpuMetric::cycles);
    const ContributorScope scope{.resource = Resource::vram, .device = 0};
    const auto* client = selectedClients(work, scope, snapshot.hardware, {time, time});
    if (!client || !client->available || hoveredContributors(&work, scope, time, range, true, hover).device != client)
        return false;
    const auto stamp = std::chrono::floor<Milliseconds>(client->begin);
    const auto* at = work.at(stamp);
    const auto v = at ? index(at->begin) - 1 : -1;
    if (v < 0 || selectedClients(work, scope, snapshot.hardware, {stamp, stamp + 1ms}) != client)
        return false;
    std::array<double, 2> bytes{};
    for (auto part : work.clients(Resource::vram, 0, *client))
        for (const auto& row : part)
            for (unsigned j = 0; j < 2; ++j)
                if (row.subject == jobs[j].refs[Job::gpu].slot)
                    bytes[j] = row.amount;
    const auto delta = bytes[v % 2] - bytes[1 - v % 2];
    std::printf("pin=%lld stream=VRAM trigger=%d worker=%u delta=%.0f\n", time.count(), v, jobs[v % 2].pids[Job::gpu],
                delta);
    return ok && delta == 64 * 1024 * 1024;
}

inline void observe(const CpuSnapshot& snapshot, const WorkloadHistory& work, const TimelineView& view, bool visible) {
    if (!visible) {
        if (!hidden) {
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
        if (!count || latest.end <= triggers[count - 1].scan)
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
        passed = verify(snapshot, work, pin->begin);
        passed &= verify(snapshot, work, middle(i - 1));
        passed &= verify(snapshot, work, middle(i + 1));
        return;
    }
    if (count == static_cast<int>(triggers.size()) || (count && triggers[count - 1].scan == latest.end))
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
