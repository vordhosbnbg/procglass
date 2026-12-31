#include "AllocationCounter.hpp"
#include "app/TrayReadings.hpp"
#include "collect/AttributionCapture.hpp"
#include <cmath>
#include <cstdio>

namespace {
using namespace procglass;
using namespace std::chrono_literals;

void check(bool ok, int tick, int line) {
    if (!ok) {
        std::fprintf(stderr, "Replay mismatch at interval %d, line %d\n", tick, line);
        std::exit(1);
    }
}
#define VERIFY(ok) check(bool(ok), tick, __LINE__)

constexpr auto start = 2s;
constexpr auto finish = start + WorkloadHistory::retention;
constexpr auto networkOffset = 3ms;
struct Burst {
    unsigned pid;
    double cores;
    std::uint64_t resident;
    ProcessIo disk;
    NetworkCounters network;
};
constexpr Burst bursts[]{{11, .25, 8192, {1024, 0}, {0, 2048}}, {21, .75, 16384, {0, 4096}, {8192, 0}}};

struct Recording {
    std::array<ProcessObservation, 4> tasks;
    std::array<ProcessDiskCharge, 4> disk;
    std::array<NetworkTotal, 4> network;
    AttributionCapture capture;
    Milliseconds period;
    int gap;
    Recording(Milliseconds period, int gap)
        : capture(10000, static_cast<unsigned>(WorkloadHistory::retention / period + 1),
                  ProcessGrouping::explicitBoundaries),
          period(period), gap(gap) {
        capture.reserveProcessSamples(tasks.size());
        for (unsigned i = 0; i < tasks.size(); ++i) {
            const unsigned pid = 10 + (i / 2) * 10 + i % 2;
            tasks[i].key = disk[i].key = network[i].key = {pid, pid + 100};
            tasks[i].cpuCycles = 0;
            tasks[i].parent = i % 2 ? pid - 1 : 0;
            tasks[i].command = i % 2 ? "worker.exe" : "job.exe";
        }
    }

    void append(int tick) {
        const auto end = start + (tick + 1) * period;
        const auto awake = end - (tick >= gap ? 50ms : 0ms);
        const auto& burst = bursts[(tick + 2) % 2];
        const auto& next = bursts[(tick + 3) % 2];
        for (unsigned i = 0; i < tasks.size(); ++i) {
            auto& task = tasks[i];
            // The snapshot observed at the left endpoint holds until the next scan.
            task.residentBytes = task.key.pid == next.pid ? next.resident : 0;
            disk[i].delta = {};
            if (task.key.pid == burst.pid) {
                task.cpuTicks += static_cast<std::uint64_t>(burst.cores * period.count() * 10);
                *task.cpuCycles += 5000000000ULL + burst.pid;
                disk[i].delta = burst.disk;
                network[i].bytes.received += burst.network.received;
                network[i].bytes.sent += burst.network.sent;
            }
        }
        AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}, {}, {}, period};
        input.diskCharges = disk;
        input.network = NetworkObservation{end + networkOffset, awake + networkOffset, network};
        capture.observe(end, awake, input);
        if (tick < 0)
            return;
        const std::array memory{GpuClientAmount{burst.pid, double(burst.resident)}};
        capture.observeClients(Resource::vram, 0, end - period + 5ms, memory, tick != gap, true, 0, period);
        if ((end - start) % 1s == 0ms) {
            const auto pid = bursts[((end - start) / 1s - 1) % 2].pid;
            const std::array engine{GpuClientAmount{pid, .625}};
            const auto suspended = (start + gap * period >= end - 1s && start + gap * period < end);
            capture.observeClients(Resource::gpu, 0, end - 1ms, engine, !suspended, true, 0, 1s, end - 1001ms);
        }
    }
};

struct Inspection {
    HardwareHistory hardware{1};
    HoverContributors hover;
    WorkloadRanking ranking;
    void point(const WorkloadHistory& work, Milliseconds period, int tick, int gap) {
        const auto& burst = bursts[tick % 2];
        const auto middle = start + period * tick + period / 2;
        const auto* frame = work.at(middle);
        const auto* network = work.network().at(middle + networkOffset);
        const auto* memory = work.deviceAt(Resource::vram, 0, middle - period / 2, middle);
        VERIFY(memory && memory->begin == middle - period / 2 + 5ms);
        if (tick == gap) {
            VERIFY(!frame && !network && !memory->available);
            return;
        }
        VERIFY(frame && network && network->begin == frame->begin + networkOffset);
        const auto pid = [&](SubjectSlot slot) { return work.metadata(slot).process.pid; };
        VERIFY(frame->observedPeriod == period);
        for (const auto& sample : frame->samples)
            VERIFY(sample.cpuCycles(WorkloadCounterSource::windows) ==
                   (pid(sample.subject) == burst.pid ? 5000000000ULL + burst.pid : 0));
        for (auto resource : {Resource::cpu, Resource::memory, Resource::disk, Resource::network}) {
            const auto io = resource == Resource::disk      ? IoScope::allDisks
                            : resource == Resource::network ? IoScope::allInterfaces
                                                            : IoScope::device;
            const auto& list = resource == Resource::network
                                   ? hover.prepareNetwork(work, *network)
                                   : hover.prepare(work, *frame, {.resource = resource, .io = io});
            VERIFY(list.count == 1 && !list.partial);
            const auto job = list.ranked.front().subject.slot;
            VERIFY(pid(job) == burst.pid - 1 && pid(hover.busiestMember(job)) == burst.pid);
            const auto at = resource == Resource::network ? middle + networkOffset : middle;
            ranking.prepare(work, hardware, finish, at, at, resource, primaryIoDevice, io);
            VERIFY(ranking.rows().size() == 1 && ranking.rows().front().subject.slot == job);
            const auto leader = ranking.busiestMember(job);
            VERIFY(leader != noSubject && pid(leader) == burst.pid && !ranking.partial() &&
                   ranking.observed() == period);
            const double seconds = period.count() / 1000.;
            if (io == IoScope::device) {
                VERIFY(list.ranked.front().amount == (resource == Resource::cpu ? burst.cores : burst.resident));
                VERIFY(std::abs(ranking.attributed() -
                                (resource == Resource::cpu ? burst.cores * seconds : burst.resident)) < 1e-8);
            } else {
                const auto row = ranking.memberIo(leader);
                VERIFY(row.input ==
                       (resource == Resource::disk ? burst.disk.readBytes : burst.network.received) / seconds);
                VERIFY(row.output ==
                       (resource == Resource::disk ? burst.disk.writtenBytes : burst.network.sent) / seconds);
                VERIFY(row.total() == list.ranked.front().amount && row.total() == ranking.attributed());
            }
        }
        const auto& cycles = hover.prepare(work, *frame, {.resource = Resource::cpu, .cpu = CpuMetric::cycles});
        VERIFY(cycles.measured && !cycles.partial && cycles.count == 1 &&
               cycles.ranked[0].amount == 5000000000. + burst.pid);
        const auto root = cycles.ranked[0].subject.slot;
        VERIFY(pid(root) == burst.pid - 1 && pid(hover.busiestMember(root)) == burst.pid);
        ranking.prepare(work, hardware, finish, middle, middle, Resource::cpu, primaryIoDevice, IoScope::device,
                        CpuMetric::cycles);
        VERIFY(ranking.hasCpuCycles() && !ranking.estimatedCycles() && !ranking.partial() &&
               ranking.observed() == period && !std::isfinite(ranking.machine()));
        VERIFY(ranking.attributed() == cycles.ranked[0].amount && ranking.busiestMember(root) != noSubject &&
               pid(ranking.busiestMember(root)) == burst.pid);
        const auto& vram = hover.prepareDevice(work, *memory, {.resource = Resource::vram, .device = 0});
        if (tick == gap + 1)
            VERIFY(!vram.count && vram.unresolved == 1);
        else
            VERIFY(vram.count == 1 && pid(vram.ranked[0].subject.slot) == burst.pid &&
                   vram.ranked[0].amount == burst.resident);
    }
    void range(const WorkloadHistory& work, Milliseconds period, int tick, int gap) {
        const auto a = tick / 2 - (gap < tick ? 1 : 0);
        const auto b = tick / 2;
        for (auto resource : {Resource::cpu, Resource::memory, Resource::disk, Resource::network}) {
            const auto io = resource == Resource::disk      ? IoScope::allDisks
                            : resource == Resource::network ? IoScope::allInterfaces
                                                            : IoScope::device;
            const auto offset = resource == Resource::network ? networkOffset : 0ms;
            ranking.prepare(work, hardware, finish, start + offset, finish + offset, resource, primaryIoDevice, io);
            VERIFY(ranking.observed() == (a + b) * period && ranking.partial() == (gap < tick));
            VERIFY(ranking.rows().size() == 2 && work.metadata(ranking.rows()[0].subject.slot).process.pid == 20);
            const double sum = resource == Resource::cpu      ? (.25 * a + .75 * b) * period.count() / 1000.
                               : resource == Resource::memory ? (8192. * a + 16384. * b) / (a + b)
                               : resource == Resource::disk   ? 1024. * a + 4096. * b
                                                              : 2048. * a + 8192. * b;
            VERIFY(std::abs(ranking.attributed() - sum) < 1e-6);
        }
        ranking.prepare(work, hardware, finish, start, finish, Resource::cpu, primaryIoDevice, IoScope::device,
                        CpuMetric::cycles);
        VERIFY(ranking.observed() == (a + b) * period && ranking.partial() == (gap < tick));
        VERIFY(ranking.attributed() == a * 5000000011. + b * 5000000021. && !ranking.estimatedCycles());
        VERIFY(ranking.rows().size() == 2 && work.metadata(ranking.rows()[0].subject.slot).process.pid == 20);
        for (int i = 0; i < 300; ++i) {
            const auto when = start + i * 1s + 500ms;
            const auto* engine = work.deviceAt(Resource::gpu, 0, when, when + 1ms);
            VERIFY(engine && engine->interval && engine->period == 1s);
            const auto& clients = hover.prepareDevice(work, *engine, {.resource = Resource::gpu, .device = 0});
            if (i == gap * period / 1s)
                VERIFY(!clients.measured);
            else
                VERIFY(clients.count == 1 &&
                       work.metadata(clients.ranked[0].subject.slot).process.pid == bursts[i % 2].pid);
        }
    }
};

void exitCoverage() {
    int tick = 0;
    for (const bool finalTime : {false, true}) {
        for (const bool finalCycles : {false, true}) {
            AttributionCapture capture(10000000, 4, ProcessGrouping::explicitBoundaries);
            std::array<ProcessObservation, 2> tasks{};
            for (auto& task : tasks) {
                task.key = {unsigned(++tick), 100};
                task.cpuCycles = 17;
                task.residentBytes = 2048;
            }
            AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}};
            input.period = 100ms;
            capture.observe(0ms, 0ms, input);
            ProcessExit departed{tasks.back().key, 30000};
            if (finalCycles)
                departed.cpuCycles = 78000;
            if (finalTime)
                input.exits = std::span(&departed, 1);
            input.processes = std::span(tasks).first(1);
            capture.observe(100ms, 100ms, input);
            WorkloadHistory saved;
            capture.history().publishTo(saved);
            const auto& frame = saved.frame(1);
            const auto& c = frame.coverage;
            VERIFY(c.missingTaskCpu == !finalTime && c.missingTaskCycles == !(finalTime && finalCycles));
            VERIFY(c.missingTaskMemory == 1 && c.exitedProcesses == finalTime && frame.liveSamples().size() == 1);
            HoverContributors hover;
            WorkloadRanking ranking;
            HardwareHistory hardware(1);
            for (auto scope : {ContributorScope{Resource::cpu}, ContributorScope{Resource::memory},
                               ContributorScope{.resource = Resource::cpu, .cpu = CpuMetric::cycles}}) {
                const bool partial = scope.resource == Resource::memory || !finalTime ||
                                     (scope.cpu == CpuMetric::cycles && !finalCycles);
                const auto& list = hover.prepare(saved, frame, scope);
                VERIFY(list.measured && list.partial == partial);
                ranking.prepare(saved, hardware, 100ms, 0ms, 100ms, scope.resource, primaryIoDevice, IoScope::device,
                                scope.cpu);
                VERIFY(ranking.partial() == partial && ranking.observed() == 100ms);
            }
            input.exits = {};
            capture.observe(200ms, 200ms, input);
            const auto& next = capture.history().frame(2).coverage;
            VERIFY(!next.missingTaskCpu && !next.missingTaskCycles && !next.missingTaskMemory);
        }
    }
}

void cycleEdges() {
    int tick = 0;
    ProcessObservation task;
    task.key = {17, 100};
    AttributionCapture capture(10000000, 4, ProcessGrouping::explicitBoundaries);
    AttributionInput input{std::span(&task, 1), {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = 100ms;
    const auto read = [&](std::optional<std::uint64_t> cycles, std::optional<std::uint64_t> delta) {
        task.cpuCycles = cycles;
        const auto end = tick++ * 100ms;
        capture.observe(end, end, input);
        const auto& work = capture.history();
        const auto& frame = work.frame(work.frameCount() - 1);
        VERIFY(frame.samples.size() == 1 && frame.samples.front().cpuCycles(WorkloadCounterSource::windows) == delta);
        if (delta)
            VERIFY(frame.samples.front().cpuCores == 0);
    };
    constexpr auto limit = std::uint64_t{1} << 48;
    read(0, {});
    read(limit - 2, limit - 2);
    read(0, {}); // Regression.
    read(limit - 1, {});
    read(3 * limit, {});
    read(3 * limit + 15, 15);
    WorkloadHistory saved;
    capture.history().publishTo(saved);
    read({}, {});
    read(9, {});
    read(9, 0);
    task.key.started++;
    read(10, {});
    input.coverage.source = WorkloadCounterSource::procfs;
    read(12, {});
    read(14, {});
    VERIFY(!capture.history().at(450ms) &&
           saved.at(450ms)->samples.front().cpuCycles(WorkloadCounterSource::windows) == 15);
    HoverContributors hover;
    WorkloadRanking ranking;
    HardwareHistory hardware(1);
    const ContributorScope scope{.resource = Resource::cpu, .cpu = CpuMetric::cycles};
    const auto* fallback = capture.history().at(1050ms);
    VERIFY(!capture.history().at(950ms) && fallback);
    VERIFY(!hover.prepare(capture.history(), *fallback, scope).measured);
    VERIFY(!hover.prepare(saved, *saved.at(450ms), {.resource = Resource::cpu}).count);
    VERIFY(hover.prepare(saved, *saved.at(450ms), scope).ranked[0].amount == 15);
    const auto select = [&](Milliseconds from, Milliseconds to) {
        ranking.prepare(saved, hardware, 500ms, from, to, Resource::cpu, primaryIoDevice, IoScope::device,
                        CpuMetric::cycles);
    };
    select(300ms, 500ms);
    VERIFY(ranking.partial() && ranking.attributed() == 15 && ranking.observed() == 100ms);
    select(430ms, 470ms);
    VERIFY(!ranking.partial() && ranking.attributed() == 6 && ranking.estimatedCycles());
    select(360ms, 360ms);
    VERIFY(!ranking.hasCpuCycles() && ranking.partial() && ranking.rows().empty() && ranking.observed() == 0ms);
    saved.advance(WorkloadHistory::retention + 475ms);
    select(490ms, 490ms);
    VERIFY(ranking.estimatedCycles() && ranking.attributed() == 3.75 && ranking.observed() == 25ms);
    VERIFY(hover.prepare(saved, *saved.at(490ms), scope).ranked[0].amount == 3.75);
    VERIFY(saved.at(490ms)->begin == 475ms && saved.at(490ms)->observedPeriod == 100ms);
}

void tiedJobs() {
    // At 499 ms summing the rounded rates for one and two quanta can differ from three quanta.
    int tick = 0;
    WorkloadHistory work(4);
    HardwareHistory hardware(1);
    HoverContributors hover;
    WorkloadRanking selection;
    SubjectSlot solo{}, root{}, worker{};
    for (; tick < 3; ++tick) {
        const auto begin = tick * 499ms, end = begin + 499ms;
        work.beginFrame(begin, end);
        work.coverage().source = WorkloadCounterSource::windows;
        work.coverage().processScan = true;
        if (!tick) {
            root = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
            worker = work.create(SubjectKind::process, root, LaneBoundary::inherited);
            solo = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
        }
        const auto rate = [](int ticks) { return ticks / .499 / 10000000.; };
        work.record({solo, rate(468750 + int(tick == 2))});
        work.record({root, rate(156250)});
        work.record({worker, rate(312500)});
        const auto verify = [&](std::span<const Contribution> rows) {
            VERIFY(rows.size() == 2);
            VERIFY(rows.front().subject.slot == (tick == 2 ? solo : root));
            VERIFY((rows[0].amount == rows[1].amount) == (tick != 2));
        };
        const auto& list = hover.prepare(work, work.frame(tick), {Resource::cpu});
        verify(list.rows(2));
        VERIFY(list.tiedForFirst() == (tick != 2));
        for (auto from : {begin, 0ms}) {
            selection.prepare(work, hardware, end, from, end, Resource::cpu);
            verify(selection.rows());
        }
        selection.prepare(work, hardware, end, begin, begin, Resource::cpu);
        verify(selection.rows());
        VERIFY(selection.busiestMember(root) == worker);
    }
}

void tiedWorkers() {
    WorkloadHistory work(4);
    HardwareHistory hardware(1);
    HoverContributors hover;
    WorkloadRanking selection;
    SubjectSlot job{}, a{}, b{};
    for (int tick = 0; tick < 3; ++tick) {
        const auto begin = tick * 100ms, end = begin + 100ms;
        work.beginFrame(begin, end);
        work.coverage().source = WorkloadCounterSource::windows;
        work.coverage().processScan = work.coverage().diskCharges = true;
        if (!tick) {
            job = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
            a = work.create(SubjectKind::process, job, LaneBoundary::inherited);
            b = work.create(SubjectKind::process, job, LaneBoundary::inherited);
        }
        // Two equal 15.625 ms readings, followed by a larger third
        // reading, then two equal leaders with an additional smaller worker.
        const auto last = tick == 0 ? 0 : tick == 1 ? 2 : .5;
        WorkSample newer{b, .15625, 100, 0, 100}, older{a, .15625, 0, 100, 100};
        WorkSample parent{job, last * .15625, last * 100, 0, last * 100};
        newer.setCpuCycles(37);
        older.setCpuCycles(5);
        if (tick != 2)
            parent.setCpuCycles(0);
        work.record(newer);
        work.record(older);
        work.record(parent);
        const std::array traffic{NetworkCharge{b, 100, 0}, NetworkCharge{a, 0, 100}, NetworkCharge{job, 0, last * 100}};
        VERIFY(work.recordNetwork({.begin = begin, .end = end, .measured = 3}, traffic));
        const auto& cycles =
            hover.prepare(work, *work.at(begin), {.resource = Resource::cpu, .cpu = CpuMetric::cycles});
        VERIFY(cycles.count == 1 && cycles.partial == (tick == 2) && cycles.ranked[0].amount == 42);
        VERIFY(hover.busiestMember(job) == b && !hover.tiedForBusiest(job));
        selection.prepare(work, hardware, end, begin, begin, Resource::cpu, primaryIoDevice, IoScope::device,
                          CpuMetric::cycles);
        VERIFY(selection.partial() == (tick == 2) && selection.busiestMember(job) == b &&
               !selection.tiedForBusiest(job));
        const auto expected = tick == 1 ? job : a;
        for (auto resource : {Resource::cpu, Resource::memory, Resource::disk, Resource::network}) {
            const auto io = resource == Resource::disk      ? IoScope::allDisks
                            : resource == Resource::network ? IoScope::allInterfaces
                                                            : IoScope::device;
            if (resource == Resource::network)
                hover.prepareNetwork(work, *work.network().at(begin));
            else
                hover.prepare(work, *work.at(begin), {.resource = resource, .io = io});
            VERIFY(hover.tiedForBusiest(job) == (tick != 1) && hover.busiestMember(job) == expected);
            for (auto to : {begin, end}) {
                selection.prepare(work, hardware, end, begin, to, resource, primaryIoDevice, io);
                VERIFY(selection.tiedForBusiest(job) == (tick != 1) && selection.busiestMember(job) == expected);
            }
            selection.prepare(work, hardware, end, 0ms, end, resource, primaryIoDevice, io);
            VERIFY(selection.tiedForBusiest(job) && selection.busiestMember(job) == (tick == 1 ? job : a));
        }
    }
}

void replay(Milliseconds period, bool suspend) {
    const auto count = static_cast<int>(WorkloadHistory::retention / period);
    const auto gap = suspend ? count / 2 : count + 1;
    Recording recording(period, gap);
    WorkloadHistory live, held;
    Inspection inspect;
    for (int tick = -2; tick < 0; ++tick)
        recording.append(tick);
    allocations = 0;
    for (int tick = 0; tick < count; ++tick) {
        counting = tick >= 20;
        recording.append(tick);
        recording.capture.history().publishTo(live);
        inspect.point(live, period, tick, gap);
        counting = false;
        if (tick == 19)
            recording.capture.history().publishTo(held);
    }
    const int tick = count;
    std::printf("period=%lld ms intervals=%d gaps=%d warmed allocations=%u\n", static_cast<long long>(period.count()),
                count, int(suspend), allocations);
    VERIFY(!allocations);
    inspect.range(live, period, tick, gap);
    const auto tray = trayCharges(inspect.hover, live, Resource::network, finish + networkOffset);
    VERIFY(tray.list && tray.list->count == 1 && live.metadata(tray.list->ranked[0].subject.slot).process.pid == 20);

    // All workers exit. Reopen with a fresh reader, then stall it through producer eviction.
    recording.capture.observe(finish + period, finish + period - (suspend ? 50ms : 0ms),
                              {{}, {.processScan = true, .source = WorkloadCounterSource::windows}, {}, {}, period});
    WorkloadHistory reopened;
    recording.capture.history().publishTo(reopened);
    recording.capture.advance(finish + 301s);
    VERIFY(!recording.capture.history().frameCount() && reopened.frame(reopened.frameCount() - 1).samples.empty());
    inspect.point(held, period, 0, gap);
    for (int i = 0; i < count; ++i) {
        inspect.point(live, period, i, gap);
        if (i)
            inspect.point(reopened, period, i, gap);
    }
}
} // namespace
int main() {
    exitCoverage();
    cycleEdges();
    tiedJobs();
    tiedWorkers();
    for (const auto period : {100ms, 500ms}) {
        replay(period, false);
        replay(period, true);
    }
}
