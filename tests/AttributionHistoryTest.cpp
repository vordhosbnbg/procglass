#include "collect/AttributionCapture.hpp"
#include "core/WorkloadRanking.hpp"
#include "core/WorkloadTracks.hpp"
#include <cmath>
#include <cstdio>

using namespace procglass;
using namespace std::chrono_literals;
namespace {
ProcessObservation proc(unsigned pid, unsigned parent, const char* exe, std::string group = "/app/terminal.scope") {
    ProcessObservation p;
    p.key = {pid, 100 + pid};
    p.parent = parent;
    p.session = 10;
    p.group = 10;
    p.terminal = 42;
    p.cgroup = std::move(group);
    p.command = exe;
    p.executable = std::string("/opt/bin/") + exe;
    p.arguments = std::string(exe) + " --job";
    p.cpuTicks = 100;
    p.io = ProcessIo{1000, 2000};
    p.residentBytes = 4096;
    return p;
}
const WorkSample* find(const WorkloadHistory& h, std::size_t frame, unsigned pid, bool group = false) {
    for (const auto& v : h.frame(frame, group ? SubjectKind::cgroup : SubjectKind::process).samples) {
        const auto& meta = h.metadata(v.subject);
        if (group ? meta.kind == SubjectKind::cgroup && meta.groupId == pid
                  : meta.kind == SubjectKind::process && meta.process.pid == pid)
            return &v;
    }
    return nullptr;
}
bool processSwap() {
    AttributionCapture capture(100, 4);
    auto task = proc(45, 1, "idle");
    AttributionInput input{std::span(&task, 1), {.processScan = true}};
    const auto observe = [&](int tick, std::optional<std::uint64_t> bytes) {
        task.swapBytes = bytes;
        capture.observe(tick * 4s, tick * 4s, input);
        const auto& history = capture.history();
        const auto& frame = history.frame(history.frameCount() - 1);
        return frame.samples.front().swapBytes(frame.coverage.source);
    };
    if (std::isfinite(observe(0, 0)) || observe(1, 8192) != 0 || observe(2, 4096) != 8192)
        return false;
    WorkloadHistory saved;
    capture.history().publishTo(saved);
    if (std::isfinite(observe(3, {})) || std::isfinite(observe(4, 1024)))
        return false;
    ++task.key.started;
    if (std::isfinite(observe(5, 2048)) || observe(6, 4096) != 2048)
        return false;
    const auto* old = saved.at(5s);
    WorkSample windows{0};
    windows.setCpuCycles(1000);
    return old && old->samples.front().swapBytes(old->coverage.source) == 8192 &&
           !old->samples.front().cpuCycles(old->coverage.source) &&
           !std::isfinite(windows.swapBytes(WorkloadCounterSource::windows));
}
bool incrementalFrames() {
    WorkloadHistory source(6), reader(6), delayed(2);
    const auto append = [](WorkloadHistory& history, int tick, double value) {
        history.beginFrame(tick * 100ms, (tick + 1) * 100ms);
        const auto slot = history.create(SubjectKind::process, noSubject, LaneBoundary::root);
        history.record(WorkSample{slot, value});
    };
    for (int i = 0; i < 5; ++i)
        append(source, i, i);
    if (source.publishTo(reader) != 5 || source.publishTo(delayed) != 5)
        return false;
    // The old tail was published early, then gained coverage and another sample.
    source.coverage().omitted = 17;
    const auto extra = source.create(SubjectKind::process, noSubject, LaneBoundary::root);
    source.record(WorkSample{extra, 42});
    append(source, 5, 5);
    source.advance(300s + 50ms);
    if (source.publishTo(reader) != 2 || reader.frame(0).begin != 50ms || reader.frame(4).coverage.omitted != 17 ||
        reader.frame(4).samples.size() != 2 || reader.frame(4).samples.back().cpuCores != 42 ||
        delayed.frame(0).begin != 0ms || delayed.frame(4).samples.size() != 1)
        return false;
    // A wrap can retain a partial overlap. A slower reader can miss the whole ring.
    for (int i = 6; i < 13; ++i) {
        append(source, i, i);
        if (source.publishTo(reader) != 1 || reader.frame(0).samples[0].cpuCores != i - 5)
            return false;
    }
    if (source.publishTo(delayed) != 6 || delayed.frame(0).samples[0].cpuCores != 7)
        return false;
    // Identical positions and revisions in another capture do not imply shared records.
    WorkloadHistory replacement(6);
    for (int i = 0; i < 13; ++i)
        append(replacement, i, 100 + i);
    if (replacement.publishTo(reader) != 6 || reader.frame(2).samples[0].cpuCores != 109)
        return false;
    return source.publishTo(reader) == 6 && reader.frame(2).samples[0].cpuCores == 9;
}

bool processJoin() {
    AttributionCapture capture(100, 2);
    // The parents share an index bucket. Submit the first scan in reverse order.
    constexpr unsigned other = 10 + 2 * ProcessObservation::limit;
    std::array tasks{proc(other + 1, other, "second"), proc(other, 0, "root-b"), proc(11, 10, "first"),
                     proc(10, 0, "root-a")};
    AttributionInput input{};
    input.processes = tasks;
    input.coverage.processScan = true;
    capture.observe(0ms, 0ms, input);
    std::ranges::reverse(tasks);
    tasks[1].cpuTicks += 50;
    ++tasks[3].key.started;
    capture.observe(1s, 1s, input);
    const auto& history = capture.history();
    const auto* a = find(history, 1, 11);
    const auto* b = find(history, 1, other + 1);
    if (!a || !b || a->cpuCores != .5 || std::isfinite(b->cpuCores))
        return false;
    const auto parentA = history.metadata(a->subject).parent;
    const auto parentB = history.metadata(b->subject).parent;
    if (parentA == noSubject || parentB == noSubject || history.metadata(parentA).process.pid != 10 ||
        history.metadata(parentB).process.pid != other)
        return false;
    input.processes = {};
    capture.observe(2s, 2s, input);
    capture.observe(3s, 3s, input);
    if (history.retiredSubjects() != 5)
        return false;
    input.processes = tasks;
    capture.observe(4s, 4s, input);
    return history.retiredSubjects() == 5 && history.slots() == 5 && history.frame(1).samples.size() == 4;
}

bool networkHistory() {
    AttributionCapture capture(10000000, 12, ProcessGrouping::explicitBoundaries);
    std::array tasks{proc(1, 0, "job"), proc(2, 1, "worker"), proc(3, 0, "other")};
    std::array counters{NetworkTotal{tasks[0].key, {}}, NetworkTotal{tasks[1].key, {10, 20}},
                        NetworkTotal{tasks[2].key, {100, 200}}};
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}, {}, {}, 100ms};
    const auto observe = [&](Milliseconds t, Milliseconds network, unsigned denied = 0) {
        input.network = NetworkObservation{network, network, std::span(counters).subspan(denied), denied};
        capture.observe(t, t, input);
    };
    const auto& work = capture.history();
    observe(0ms, 3ms);
    counters[1].bytes.sent += 200;
    counters[2].bytes.received += 150;
    observe(100ms, 103ms);
    counters[2].bytes.received += 250;
    observe(200ms, 228ms);
    WorkloadHistory saved;
    work.publishTo(saved);
    const auto* first = saved.network().at(102ms);
    const auto* second = saved.network().at(103ms);
    if (!first || !second || saved.network().at(2ms) || saved.network().at(228ms) || first->begin != 3ms ||
        first->end != 103ms || first->partial() || first->measured != 3 || first->count != 2 || second->end != 228ms ||
        second->count != 1)
        return false;
    const auto job = saved.metadata(find(saved, 1, 1)->subject).ref;
    const auto worker = find(saved, 1, 2)->subject;
    const auto other = saved.metadata(find(saved, 1, 3)->subject).ref;
    HoverContributors hover;
    const auto& jobs = hover.prepareNetwork(saved, *first);
    if (jobs.count != 2 || jobs.ranked[0].subject != job || jobs.ranked[0].amount != 2000 ||
        !hover.networkLeader(saved, *first, job.slot) || hover.networkLeader(saved, *first, job.slot)->sent != 2000 ||
        hover.networkLeader(saved, *second, job.slot) || hover.busiestMember(job.slot) != worker ||
        hover.prepareNetwork(saved, *first, job).ranked[0].subject.slot != worker ||
        hover.prepareNetwork(saved, *second).ranked[0].subject != other ||
        hover.prepare(saved, saved.frame(1), {.resource = Resource::network, .device = 0}).measured)
        return false;
    WorkloadRanking ranking;
    HardwareHistory hardware(8);
    const auto rank = [&](const WorkloadHistory& source, Milliseconds from, Milliseconds to) {
        ranking.prepare(source, hardware, 1s, from, to, Resource::network, primaryIoDevice, IoScope::allInterfaces);
    };
    rank(saved, 102ms, 102ms);
    if (ranking.rows().size() != 2 || ranking.rows()[0].subject != job || ranking.rows()[0].amount != 2000)
        return false;
    rank(saved, 103ms, 103ms);
    if (ranking.rows().size() != 1 || ranking.rows()[0].subject != other || ranking.rows()[0].amount != 2000)
        return false;
    rank(saved, 53ms, 203ms);
    if (ranking.rows().size() != 2 || ranking.rows()[0].amount != 275 || ranking.rows()[1].amount != 100 ||
        ranking.busiestMember(job.slot) != worker || ranking.memberIo(worker).output != 100 ||
        ranking.memberIo(other.slot).input != 275 || ranking.observed() != 150ms || ranking.partial() ||
        std::isfinite(ranking.machine()))
        return false;
    ranking.prepare(saved, hardware, 1s, 53ms, 203ms, Resource::network, 0);
    if (!ranking.rows().empty() || ranking.observed().count())
        return false;
    counters[1].bytes.sent = 0;
    ++tasks[2].key.started;
    counters[2].key = tasks[2].key;
    observe(300ms, 303ms, 1);
    const auto* lost = work.network().at(280ms);
    if (!lost || lost->denied != 1 || lost->missing != 3 || lost->measured ||
        hover.prepareNetwork(work, *lost).measured)
        return false;
    observe(400ms, 403ms, 1);
    const auto* idle = work.network().at(380ms);
    if (!idle || !idle->partial() || idle->measured != 2 || idle->count || !hover.prepareNetwork(work, *idle).measured)
        return false;
    input.network.reset();
    capture.observe(500ms, 500ms, input);
    observe(600ms, 604ms);
    counters[1].bytes.sent += 1000;
    input.network = NetworkObservation{704ms, 604ms, counters};
    capture.observe(700ms, 700ms, input);
    rank(work, 3ms, 704ms);
    return ranking.observed() == 325ms && ranking.partial() && !work.network().at(405ms) && !work.network().at(675ms) &&
           saved.charges(*first)[0][0].sent == 2000;
}

bool networkExit(Milliseconds period) {
    AttributionCapture capture(10000000, 4, ProcessGrouping::explicitBoundaries);
    std::array tasks{proc(1, 0, "job"), proc(2, 1, "worker")};
    const auto key = tasks[1].key;
    std::array totals{NetworkTotal{tasks[0].key, {}}, NetworkTotal{key, {10, 20}}};
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}, {}, {}, period};
    const auto observe = [&](int tick, std::span<const NetworkTotal> live, std::span<const NetworkTotal> exits = {},
                             bool suspended = false) {
        const auto time = tick * period;
        const auto awake = time - (suspended ? 50ms : 0ms);
        input.network = NetworkObservation{time + 3ms, awake + 3ms, live, 0, 0, exits};
        capture.observe(time, awake, input);
    };
    const auto& work = capture.history();
    observe(0, totals);
    // The CPU scan has no exit row and the worker is gone. Keep its
    // network delta on the original lifetime and on the network clock.
    input.processes = std::span(tasks).first(1);
    const auto root = std::span(totals).first(1);
    NetworkTotal exit{key, {60, 170}};
    observe(1, root, std::span(&exit, 1));
    const auto* first = work.network().at(period);
    if (!first || first->begin != 3ms || first->end != period + 3ms || first->exited != 1 || first->measured != 2 ||
        first->missing || !first->partial() || first->count != 1 || work.frame(1).samples.size() != 1)
        return false;
    WorkloadHistory saved;
    work.publishTo(saved);
    const auto* held = saved.network().at(period);
    const auto job = work.metadata(find(work, 1, 1)->subject).ref;
    HoverContributors hover;
    const auto& list = hover.prepareNetwork(work, *first);
    const auto worker = hover.busiestMember(job.slot);
    if (!held || !list.partial || list.count != 1 || list.ranked.front().subject != job || worker == noSubject ||
        work.metadata(worker).process != key || list.ranked.front().amount != 200000. / period.count())
        return false;
    const auto original = work.metadata(worker).ref;
    HardwareHistory hardware(8);
    WorkloadRanking ranking;
    const auto rank = [&](const WorkloadHistory& source, Milliseconds begin, Milliseconds end) {
        ranking.prepare(source, hardware, end + period, begin, end, Resource::network, primaryIoDevice,
                        IoScope::allInterfaces);
    };
    rank(saved, period, period);
    if (!ranking.partial() || ranking.memberIo(worker).output != 150000. / period.count())
        return false;
    rank(saved, 3ms, period + 3ms);
    if (ranking.busiestMember(job.slot) != worker || ranking.memberIo(worker).input != 50 ||
        ranking.memberIo(worker).output != 150 || ranking.observed() != period || !ranking.partial())
        return false;
    // An old exit is never a new baseline. A signaled process can still
    // appear in the earlier process snapshot.
    observe(2, root, std::span(&exit, 1));
    const auto* after = work.network().at(2 * period);
    if (!after || after->count || after->partial() || after->exited || after->measured != 1)
        return false;
    input.processes = tasks;
    ++tasks[1].key.started;
    totals[1].key = tasks[1].key;
    observe(3, totals);
    exit = {tasks[1].key, {10, 120}};
    observe(4, root, std::span(&exit, 1));
    const auto* raced = work.network().at(4 * period);
    if (!raced || raced->exited != 1 || raced->missing || raced->count != 1 ||
        work.metadata(work.charges(*raced)[0][0].subject).process != exit.key)
        return false;
    // Reuse the PID in the very scan reporting the old exit. The new
    // lifetime lacks a baseline. A regressing counter stays missing.
    ++tasks[1].key.started;
    totals[1].key = tasks[1].key;
    observe(5, totals);
    exit = {tasks[1].key, {70, 20}};
    ++tasks[1].key.started;
    totals[1].key = tasks[1].key;
    observe(6, totals, std::span(&exit, 1));
    const auto* reused = work.network().at(6 * period);
    if (!reused || reused->measured != 2 || reused->exited != 1 || reused->missing != 1 || reused->count != 1 ||
        work.metadata(work.charges(*reused)[0][0].subject).process != exit.key)
        return false;
    exit = {tasks[1].key, {9, 400}};
    input.processes = std::span(tasks).first(1);
    observe(7, root, std::span(&exit, 1));
    const auto* reset = work.network().at(7 * period);
    if (!reset || reset->exited || reset->missing != 1 || reset->count)
        return false;
    input.processes = tasks;
    observe(8, totals);
    exit = {tasks[1].key, {70, 120}};
    observe(9, root, std::span(&exit, 1), true);
    if (work.network().at(9 * period) || !work.contains(original))
        return false;
    capture.advance(310s);
    return !work.contains(original) && saved.contains(original) && saved.network().at(period) == held &&
           saved.charges(*held)[0][0].subject == worker && saved.metadata(worker).lane == job.slot;
}

bool networkWrap() {
    WorkloadHistory work(1), delayed;
    work.beginFrame(0ms, 1ms);
    std::array<NetworkCharge, 32> rows;
    for (auto& row : rows) {
        const auto slot = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
        work.record(WorkSample{slot});
        row = {slot, 5, 0};
    }
    const auto original = work.metadata(rows.front().subject).ref;
    for (unsigned i = 0; i <= WorkloadHistory::networkChargeLimit / rows.size(); ++i) {
        rows[0].sent = i;
        if (!work.recordNetwork({.begin = i * 100ms, .end = (i + 1) * 100ms, .measured = 32}, rows))
            return false;
        if (i == 1) {
            work.publishTo(delayed);
            work.beginFrame(100ms, 200ms);
        }
    }
    const auto* old = delayed.network().at(50ms);
    const auto* newest = work.network().at(204850ms);
    if (!old || !newest || work.network().at(50ms) || !work.network().at(150ms) ||
        work.charges(*newest)[0][0].sent != 2048 || delayed.charges(*old)[0][0].sent != 0 ||
        work.recordNetwork({.begin = 204850ms, .end = 205000ms, .measured = 32}, rows))
        return false;
    work.advance(300150ms);
    if (work.network().at(149ms) || !work.network().at(150ms) || work.network().at(150ms)->begin != 150ms)
        return false;
    work.advance(550s);
    return !work.contains(original) && delayed.contains(original) && delayed.network().at(50ms) == old;
}

bool windowsDiskCharges() {
    AttributionCapture capture(10000000, 12, ProcessGrouping::explicitBoundaries);
    std::array tasks{proc(1, 0, "job"), proc(2, 1, "worker"), proc(3, 0, "other")};
    std::array charges{ProcessDiskCharge{tasks[0].key, {20, 0}}, ProcessDiskCharge{tasks[1].key, {0, 100}},
                       ProcessDiskCharge{tasks[2].key, {60, 50}}};
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}, {}, {}, 100ms};
    input.diskCharges = charges;
    std::array transfers{TransferCounter{{tasks[2].key, 1, false}, 0, 0}};
    input.transfers.counters = transfers;
    input.transfers.disks.set(1);
    input.transfers.primaryDisk = 1;
    capture.observe(0ms, 0ms, input);
    transfers.front().input = 1;
    capture.observe(125ms, 125ms, input);
    charges[0].delta = {};
    charges[1].delta = {};
    charges[2].delta = {120, 80};
    capture.observe(225ms, 225ms, input);
    WorkloadHistory saved;
    const auto& work = capture.history();
    work.publishTo(saved);
    const auto& frame = saved.frame(1);
    if (saved.frame(0).coverage.diskCharges || !frame.coverage.diskCharges || frame.coverage.missingTaskIo ||
        find(saved, 1, 2)->writeRate != 800 || find(saved, 1, 2)->readRate != 0)
        return false;
    const auto job = saved.metadata(find(saved, 1, 1)->subject).ref;
    const auto other = saved.metadata(find(saved, 1, 3)->subject).ref;
    const auto worker = find(saved, 1, 2)->subject;
    HoverContributors hover;
    const ContributorScope all{.resource = Resource::disk, .io = IoScope::allDisks};
    const auto& jobs = hover.prepare(saved, frame, all);
    if (jobs.partial || jobs.count != 2 || jobs.ranked[0].subject != job || jobs.ranked[0].amount != 960 ||
        hover.busiestMember(job.slot) != worker)
        return false;
    const auto& physical = hover.prepare(saved, frame, {Resource::disk});
    if (physical.count != 1 || physical.ranked[0].subject != other || physical.ranked[0].amount != 8 ||
        hover.prepare(saved, frame, {.resource = Resource::disk, .device = 2}).measured ||
        hover.prepare(saved, frame, {.resource = Resource::disk, .device = 1, .io = IoScope::allDisks}).measured)
        return false;
    auto members = all;
    members.lane = job;
    if (hover.prepare(saved, frame, members).ranked[0].subject.slot != worker)
        return false;
    WorkloadTracks tracks;
    tracks.prepare(saved, job);
    if ((*tracks.at(50ms))[WorkMetric::reads].sum != 160 || (*tracks.at(50ms))[WorkMetric::writes].sum != 800)
        return false;
    WorkloadRanking ranking;
    HardwareHistory hardware(8);
    const auto rank = [&](const WorkloadHistory& source, Milliseconds from, Milliseconds to) {
        ranking.prepare(source, hardware, 1s, from, to, Resource::disk, primaryIoDevice, IoScope::allDisks);
    };
    rank(saved, 124ms, 124ms);
    if (ranking.rows().size() != 2 || ranking.rows()[0].subject != job || ranking.rows()[0].amount != 960)
        return false;
    rank(saved, 125ms, 125ms);
    if (ranking.rows().size() != 1 || ranking.rows()[0].subject != other || ranking.rows()[0].amount != 2000)
        return false;
    rank(saved, 0ms, 175ms);
    if (ranking.rows().size() != 2 || ranking.rows()[0].amount != 210 || ranking.rows()[1].amount != 120 ||
        ranking.busiestMember(job.slot) != worker || ranking.memberIo(worker).output != 100 ||
        ranking.memberIo(other.slot).input != 120 || ranking.memberIo(other.slot).output != 90 ||
        ranking.observed() != 175ms || ranking.partial() || std::isfinite(ranking.machine()))
        return false;
    ranking.prepare(saved, hardware, 1s, 0ms, 175ms, Resource::disk);
    if (ranking.rows().size() != 1 || ranking.attributed() != 1)
        return false;
    // Neither generic I/O nor a charge from the previous owner of the PID is valid.
    tasks[0].io->readBytes += 50000;
    ++tasks[2].key.started;
    input.diskCharges = std::span(charges).subspan(1);
    capture.observe(325ms, 325ms, input);
    const auto& idle = hover.prepare(work, work.frame(3), all);
    if (!idle.measured || idle.count || !idle.partial || work.frame(3).coverage.missingTaskIo != 3 ||
        std::isfinite(find(work, 3, 1)->readRate) || std::isfinite(find(work, 3, 3)->readRate))
        return false;
    input.diskCharges = {};
    capture.observe(425ms, 425ms, input);
    if (work.frame(4).coverage.diskCharges || hover.prepare(work, work.frame(4), all).measured)
        return false;
    input.diskCharges = charges;
    capture.observe(925ms, 525ms, input);
    rank(work, 225ms, 925ms);
    return ranking.observed() == 100ms && ranking.partial() && ranking.rows().empty() &&
           !work.frame(5).coverage.diskCharges && !work.at(500ms) && saved.frame(1).coverage.diskCharges;
}
bool processTransfers(WorkloadCounterSource source) {
    AttributionCapture capture(100, 4);
    std::array tasks{proc(20, 0, "job"), proc(21, 20, "reader"), proc(22, 20, "sender")};
    const auto key = [&](unsigned i, unsigned slot, bool network) {
        return TransferCounter::Key{tasks[i].key, static_cast<std::uint8_t>(slot), network};
    };
    std::array counters{TransferCounter{key(1, 2, false), 10000, 5000}, TransferCounter{key(2, 2, true), 5000, 2000},
                        TransferCounter{key(0, 2, false)}, TransferCounter{key(2, 3, false)}};
    TrackingSources tracked;
    tracked.disks.set(2).set(3);
    tracked.interfaces.set(2).set(3);
    AttributionInput input{};
    input.processes = tasks;
    input.continuous = &tracked;
    input.period = 100ms;
    input.coverage = {.processScan = true, .source = source};
    input.transfers = {std::span(counters).first(2), tracked.disks, tracked.interfaces, 2};
    const auto& work = capture.history();
    capture.observe(0ms, 0ms, input);
    input.transfers.counters = counters;
    counters[0].input += 400;
    counters[1].output += 300;
    counters[2].output = 100;
    counters[3].input = 600;
    capture.observe(100ms, 100ms, input);
    if (work.frame(0).coverage.transfers.disks.any() || work.frame(1).transfers.size() != 4)
        return false;
    WorkloadHistory saved;
    work.publishTo(saved);
    const auto job = find(saved, 1, 20)->subject;
    const auto reader = find(saved, 1, 21)->subject;
    const auto sender = find(saved, 1, 22)->subject;
    HoverContributors hover;
    const auto& frame = saved.frame(1);
    const auto check = [&](ContributorScope scope, SubjectSlot leader, double rate) {
        const auto& list = hover.prepare(saved, frame, scope);
        return list.measured && !list.partial && list.count == 1 && list.ranked.front().subject.slot == job &&
               list.ranked.front().amount == rate && hover.busiestMember(job) == leader;
    };
    if (!check({Resource::disk}, reader, 5000) || !check({.resource = Resource::network, .device = 2}, sender, 3000) ||
        !check({.resource = Resource::disk, .device = 3}, sender, 6000))
        return false;
    const auto& idle = hover.prepare(saved, frame, {.resource = Resource::network, .device = 3});
    if (!idle.measured || idle.count)
        return false;
    HardwareHistory hardware(8);
    WorkloadRanking ranking;
    ranking.prepare(saved, hardware, 100ms, 50ms, 100ms, Resource::disk);
    if (!ranking.processTransfers() || ranking.observed() != 50ms || ranking.attributed() != 250)
        return false;
    ranking.prepare(saved, hardware, 100ms, 50ms, 100ms, Resource::disk, 3);
    if (ranking.attributed() != 300)
        return false;
    ranking.prepare(saved, hardware, 100ms, 25ms, 25ms, Resource::network, 2);
    if (ranking.attributed() != 300 || ranking.observed() != 100ms)
        return false;
    // The final bytes of a departed worker still belong to its recorded lifetime.
    const auto old = saved.metadata(reader).ref;
    tasks[1].key.started += 100;
    counters[0].input += 250;
    counters[1].output = 1;
    tracked.disks.reset(3);
    capture.observe(200ms, 200ms, input);
    const auto& second = work.frame(2);
    if (second.transfers.size() != 1 || second.transfers[0].subject != reader || second.transfers[0].input != 2500 ||
        second.coverage.transfers.disks[3] || !second.coverage.transfers.partialInterfaces[2] ||
        find(work, 2, 21)->subject == reader)
        return false;
    tracked.disks.set(3);
    input.transfers.diskLoss++;
    counters[0] = {key(1, 2, false), 50, 0};
    capture.observe(300ms, 300ms, input);
    const auto& next = work.frame(3);
    if (!next.coverage.transfers.partialDisks[2] || next.transfers.size() != 1 || next.transfers[0].input != 500 ||
        next.transfers[0].subject == reader)
        return false;
    counters[0].input += 10000;
    capture.observe(700ms, 700ms, input);
    if (work.frame(3).coverage.transfers.disks.any() || !work.frame(3).transfers.empty())
        return false;
    if (source == WorkloadCounterSource::windows) {
        ranking.prepare(work, hardware, 700ms, 100ms, 700ms, Resource::network, 3);
        if (!ranking.processTransfers() || ranking.observed() != 200ms || !ranking.partial())
            return false;
        ranking.prepare(work, hardware, 700ms, 400ms, 700ms, Resource::disk);
        if (ranking.processTransfers() || !ranking.rows().empty() || std::isfinite(ranking.machine()))
            return false;
    }
    for (int tick = 8; tick < 13; ++tick)
        capture.observe(tick * 100ms, tick * 100ms, input);
    return !work.contains(old) && saved.contains(old) && check({Resource::disk}, reader, 5000);
}

bool extraDiskLifetimes() {
    AttributionCapture capture(100);
    std::array groups{CgroupObservation{42, 0, "/parent.service", {}, {}, {{3, {0, 0}}}},
                      CgroupObservation{43, 42, "/parent.service/worker.scope", {}, {}, {{3, {0, 0}}}}};
    std::array devices{TrackedDisk{3, 73, 1}};
    TrackingSources continuous;
    continuous.disks.set(3);
    ServiceAttributionInput input{groups, {.groupScan = true}, {}, &continuous, devices};
    for (int tick = 0; tick <= 6; ++tick) {
        groups[0].otherDisks[0].io.readBytes += 4000;
        groups[1].otherDisks[0].io.readBytes += 3000;
        if (tick == 2)
            ++devices[0].generation;
        continuous.disks[3] = tick != 4;
        capture.observeServices(tick * 4s, tick * 4s, input);
        const auto& frame = capture.history().frame(tick, SubjectKind::cgroup);
        if (tick == 0 || tick == 2 || tick == 4) {
            if (!frame.devices.empty())
                return false;
        } else if (frame.devices.size() != 1 || frame.devices[0].list.count != 2 ||
                   frame.devices[0].list.ranked[0].amount != 750 || frame.devices[0].list.ranked[1].amount != 250)
            return false;
    }
    return true;
}
bool fastSourceTransitions() {
    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array tasks{proc(30, 0, "test")};
    AttributionInput input{};
    input.processes = tasks;
    input.coverage.processScan = true;
    input.period = 100ms;
    input.coverage.source = WorkloadCounterSource::bpf;
    tasks[0].cpuNanoseconds = 20000000;
    capture.observe(100ms, 100ms, input);
    tasks[0].cpuNanoseconds = 70000000;
    capture.observe(200ms, 200ms, input);
    const auto& history = capture.history();
    const auto* second = find(history, 1, 30);
    if (!second || second->cpuCores != .5 || history.frame(1).begin != 100ms)
        return false;
    const auto identity = history.metadata(second->subject).ref;
    tasks[0].cpuNanoseconds.reset();
    capture.observe(300ms, 300ms, input);
    if (std::isfinite(find(history, 2, 30)->cpuCores))
        return false;
    input.coverage.source = WorkloadCounterSource::procfs;
    capture.observe(400ms, 400ms, input);
    const auto* switched = find(history, 3, 30);
    if (!switched || std::isfinite(switched->cpuCores) || history.metadata(switched->subject).ref != identity ||
        history.frame(3).begin != 400ms)
        return false;
    tasks[0].cpuTicks += 5;
    capture.observe(500ms, 500ms, input);
    if (find(history, 4, 30)->cpuCores != .5)
        return false;
    for (int tick = 6; tick <= 3100; ++tick)
        capture.observe(tick * 100ms, tick * 100ms, input);
    WorkloadHistory reader;
    history.publishTo(reader);
    return reader.frameCapacity() == WorkloadHistory::fastFrameLimit && reader.frameCount() == 3000 &&
           reader.frame(0).begin == 10s && reader.frame(reader.frameCount() - 1).end == 310s &&
           reader.contains(identity);
}
bool failedProcfsScan() {
    AttributionCapture capture(100);
    std::array tasks{proc(30, 0, "test")};
    AttributionInput input{tasks, {.processScan = true}};
    const auto observe = [&](Milliseconds time, bool scanned) {
        tasks[0].cpuTicks += 200;
        input.coverage.processScan = scanned;
        capture.observe(time, time, input);
    };
    observe(0s, true);
    observe(4s, true);
    observe(8s, false);
    observe(12s, true);
    observe(16s, true);
    const auto& history = capture.history();
    const auto* before = history.at(2s);
    const auto* after = history.at(12s);
    const auto* measured = find(history, 4, 30);
    return before && before->begin == 0s && before->end == 4s && !history.at(4s) && !history.at(8s) &&
           !history.at(11s) && after && after->begin == 12s && after->end == 16s && measured &&
           measured->cpuCores == .5;
}
bool independentServiceIntervals() {
    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array tasks{proc(30, 0, "test")};
    std::array groups{CgroupObservation{42, 0, "/parent.service", 200000, ProcessIo{100, 200}, {}}};
    AttributionInput process{tasks, {.processScan = true, .source = WorkloadCounterSource::bpf}, {}, {}, 100ms};
    ServiceAttributionInput service{groups, {.groupScan = true}, DiskStamp{1, 1}, {}, {}, 0, 500ms};
    capture.observeServices(100ms, 100ms, service);
    for (unsigned tick = 1; tick <= 8; ++tick) {
        tasks[0].cpuNanoseconds = tick < 4 ? 100000000 : 150000000;
        tasks[0].cgroupId = tick < 4 ? 41 : 42;
        if (tick == 4)
            tasks[0].cgroup = "/parent.service";
        capture.observe(tick * 100ms, tick * 100ms, process);
    }
    const auto& h = capture.history();
    WorkloadHistory reader;
    h.publishTo(reader);
    const auto before = h.publicationId();
    groups[0].cpuMicros = 250000;
    groups[0].deviceIo = ProcessIo{600, 200};
    capture.observeServices(600ms, 600ms, service);
    const std::array gpu{GpuClientAmount{30, .6}};
    capture.observeClients(Resource::gpu, 0, 350451us, gpu, true, true, 0);
    if (h.publicationId() == before || reader.at(450ms, SubjectKind::cgroup) ||
        h.frame(h.frameCount() - 1).end != 800ms || h.publishTo(reader) != 1)
        return false;
    const auto* group = reader.at(350ms, SubjectKind::cgroup);
    const auto* task = reader.at(350ms);
    const auto* device = reader.deviceAt(Resource::gpu, 0, 350ms, 351ms);
    if (!group || !task || group->begin != 100ms || group->end != 600ms || !group->coverage.groupScan ||
        task->begin != 300ms || task->end != 400ms || task->samples.front().cpuCores != .5 ||
        task->coverage.migratingTasks != 1 || reader.metadata(task->samples.front().subject).groupId != 42 ||
        reader.metadata(task->samples.front().subject).cgroup != "/parent.service" || !device ||
        device->begin != 350451us || device->count != 1 || group->samples.front().cpuCores != .1 ||
        group->samples.front().readRate != 1000 || group->samples.front().writeRate != 0 ||
        reader.at(600ms, SubjectKind::cgroup))
        return false;
    const auto identity = reader.metadata(group->samples.front().subject).ref;
    groups[0].cpuMicros = 5000; // A counter reset supplies a baseline.
    capture.observeServices(1100ms, 1100ms, service);
    capture.observeServices(1600ms, 1600ms, service);
    if (std::isfinite(h.at(900ms, SubjectKind::cgroup)->samples.front().cpuCores) ||
        h.at(1350ms, SubjectKind::cgroup)->samples.front().cpuCores != 0)
        return false;
    service.coverage.groupScan = false;
    capture.observeServices(2100ms, 2100ms, service);
    if (h.at(1800ms, SubjectKind::cgroup)->coverage.groupScan)
        return false;
    capture.observe(302s, 302s, process);
    return !h.contains(identity) && reader.contains(identity) && !h.at(350ms, SubjectKind::cgroup);
}
bool lateInvocation() {
    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array<ProcessObservation, 1> tasks;
    auto& task = tasks.front();
    task.key = {30, 123};
    task.cpuNanoseconds = 100000000;
    task.cgroupId = 42;
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::bpf}, {}, {}, 100ms};
    capture.observe(100ms, 100ms, input);
    task.cpuNanoseconds = 150000000;
    capture.observe(200ms, 200ms, input);
    const auto& history = capture.history();
    WorkloadHistory reader;
    history.publishTo(reader);
    const auto initial = reader.at(150ms)->samples.front().subject;
    const auto identity = reader.metadata(initial).ref;
    task.command = "test";
    task.executable = "/opt/bin/test";
    task.invocationObserved = 220ms;
    task.cpuNanoseconds = 175000000;
    capture.observe(300ms, 300ms, input);
    if (reader.metadata(initial).invocationObserved || history.publishTo(reader) != 1)
        return false;
    const auto sample = reader.at(250ms)->samples.front();
    return reader.metadata(initial).ref == identity && reader.metadata(initial).invocationObserved == 220ms &&
           reader.metadata(initial).name() == "test" && reader.at(150ms)->samples.front().cpuCores == .5 &&
           sample.subject == initial && sample.cpuCores == .25;
}
bool exitedInvocation() {
    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array<ProcessObservation, 1> tasks;
    auto& task = tasks.front();
    task.key = {30, 123};
    task.cpuNanoseconds = 100000000;
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::bpf}, {}, {}, 100ms};
    capture.observe(100ms, 100ms, input);
    task.cpuNanoseconds = 120000000;
    capture.observe(200ms, 200ms, input);
    const auto& history = capture.history();
    const auto slot = history.at(150ms)->samples.front().subject;
    task.command = "test";
    task.executable = "/opt/bin/test";
    task.invocationObserved = 220ms;
    input.processes = {};
    const std::array<const ProcessObservation*, 1> replies{&task};
    input.resolvedInvocations = replies;
    capture.observe(300ms, 300ms, input);
    const auto* past = history.at(150ms);
    return history.frame(2).samples.empty() && past && past->samples.front().subject == slot &&
           std::abs(past->samples.front().cpuCores - .2) < 1e-8 && history.metadata(slot).name() == "test" &&
           history.metadata(slot).invocationObserved == 220ms;
}
bool independentGpuActivity() {
    constexpr auto time = 437123us;
    GpuUsageBatch batch;
    batch.append(time, 30, 85, 5);
    batch.append(time, 30, 10, 20); // Duplicate PID, different maxima for each counter.
    batch.append(time, 31, 15, 90);
    batch.append(time, 32, 101, 70);
    batch.append(time, 33, 50, 101);
    batch.append(time, 34, 0, 0);
    if (batch.points.size() != 5 || batch.omitted)
        return false;
    std::array<GpuClientAmount, 5> clients;
    for (unsigned i = 0; i < clients.size(); ++i)
        clients[i] = batch.points[i].client;
    batch.append(time, 35, 101, 101);
    if (batch.points.size() != 5 || batch.omitted != 1)
        return false;

    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array tasks{proc(30, 0, "compute"), proc(31, 0, "memory"), proc(32, 0, "memory-only"),
                     proc(33, 0, "compute-only"), proc(34, 0, "idle")};
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::bpf}, {}, {}, 100ms};
    for (unsigned tick = 1; tick <= 7; ++tick)
        capture.observe(tick * 100ms, tick * 100ms, input);
    capture.observeClients(Resource::gpu, 0, time, clients, true, true, 0);
    WorkloadHistory reader;
    capture.history().publishTo(reader);
    const auto* frame = reader.deviceAt(Resource::gpu, 0, 400ms, 500ms);
    if (!frame || frame->begin != time || frame->count != 5)
        return false;
    HoverContributors ranking;
    const ContributorScope scope{.resource = Resource::gpu, .device = 0, .gpuCounters = true};
    const auto& sm = ranking.prepareDevice(reader, *frame, scope);
    const auto& memory = ranking.prepareDevice(reader, *frame, scope, ClientMetric::memoryActivity);
    const auto matches = [&](const ContributorList& list, unsigned rank, unsigned pid, double value) {
        return reader.metadata(list.ranked[rank].subject.slot).process.pid == pid && list.ranked[rank].amount == value;
    };
    return sm.count == 3 && memory.count == 3 && sm.rows(0).empty() && memory.rows(1).size() == 1 && sm.partial &&
           memory.partial && sm.omitted == 1 && memory.omitted == 1 && matches(sm, 0, 30, .85) &&
           matches(sm, 1, 33, .50) && matches(sm, 2, 31, .15) && matches(memory, 0, 31, .90) &&
           matches(memory, 1, 32, .70) && matches(memory, 2, 30, .20);
}
bool delayedDeviceObservations() {
    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array tasks{proc(30, 0, "test")};
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::bpf}, {}, {}, 100ms};
    for (unsigned tick = 1; tick <= 8; ++tick) {
        tasks[0].cpuNanoseconds = tick * 100000000;
        if (tick == 6)
            ++tasks[0].key.started; // Reused PID between the 500 and 600 ms observations.
        capture.observe(tick * 100ms, tick * 100ms, input);
    }
    const auto& history = capture.history();
    WorkloadHistory reader;
    history.publishTo(reader);
    const std::array first{GpuClientAmount{30, .65}};
    const std::array second{GpuClientAmount{30, .82, 41}};
    capture.observeClients(Resource::gpu, 0, 437123us, first, true, true, 0);
    capture.observeClients(Resource::gpu, 0, 541234us, second, true, true, 0);
    capture.observeClients(Resource::vram, 0, 513ms, {}, true, true, 0);
    if (reader.deviceAt(Resource::gpu, 0, 400ms, 500ms) || history.frame(history.frameCount() - 1).end != 800ms ||
        history.publishTo(reader))
        return false;
    const auto* a = reader.deviceAt(Resource::gpu, 0, 400ms, 500ms);
    const auto* b = reader.deviceAt(Resource::gpu, 0, 500ms, 600ms);
    const auto* memory = reader.deviceAt(Resource::vram, 0, 500ms, 600ms);
    if (!a || !b || !memory || a->begin != 437123us || b->begin != 541234us || memory->begin != 513ms ||
        reader.deviceAt(Resource::gpu, 0, 600ms, 700ms))
        return false;
    HoverContributors hover;
    const auto ranked = hover.prepareDevice(reader, *a, {Resource::gpu, {}, {}, 0});
    const auto missing = hover.prepareDevice(reader, *a, {Resource::gpu, {}, {}, 0}, ClientMetric::memoryActivity);
    const auto unresolved = hover.prepareDevice(reader, *b, {Resource::gpu, {}, {}, 0});
    const auto reused = hover.prepareDevice(reader, *b, {Resource::gpu, {}, {}, 0}, ClientMetric::memoryActivity);
    const auto empty = hover.prepareDevice(reader, *memory, {Resource::vram, {}, {}, 0});
    std::array overlapping{tasks[0], tasks[0]};
    ++overlapping[1].key.started;
    input.processes = overlapping;
    input.coverage.source = WorkloadCounterSource::scheduler;
    capture.observe(900ms, 900ms, input);
    capture.observe(1000ms, 1000ms, input);
    capture.observe(1100ms, 1100ms, input);
    capture.observeClients(Resource::gpu, 0, 1050ms, second, true, true, 0);
    const auto* ambiguous = history.deviceAt(Resource::gpu, 0, 1000ms, 1100ms);
    const auto ambiguousRows =
        ambiguous ? hover.prepareDevice(history, *ambiguous, {Resource::gpu, {}, {}, 0}) : ContributorList{};
    return ranked.measured && ranked.count == 1 && ranked.ranked[0].amount == .65 &&
           reader.metadata(ranked.ranked[0].subject.slot).process.started + 1 == tasks[0].key.started &&
           !missing.measured && missing.omitted == 1 && !missing.count && reused.unresolved == 1 && !reused.count &&
           unresolved.unresolved == 1 && !unresolved.count && empty.measured && !empty.count &&
           ambiguousRows.unresolved == 1 && !ambiguousRows.count;
}
bool schedulerContinuity() {
    AttributionCapture capture(100, WorkloadHistory::fastFrameLimit);
    std::array tasks{proc(30, 0, "running"), proc(31, 30, "short-worker")};
    AttributionInput input{
        std::span(tasks).first(1), {.processScan = true, .source = WorkloadCounterSource::scheduler}, {}, {}, 100ms};
    tasks[0].cpuNanoseconds = 100000000;
    capture.observe(100ms, 100ms, input);
    input.processes = tasks;
    tasks[0].cpuNanoseconds = 175000000;
    tasks[1].cpuNanoseconds = 2000000;
    capture.observe(200ms, 200ms, input);
    const auto& history = capture.history();
    const auto* running = find(history, 1, 30);
    const auto* worker = find(history, 1, 31);
    if (!running || !worker || running->cpuCores != .75 || worker->cpuCores != .02)
        return false;
    input.coverage.omitted = 1;
    tasks[0].cpuNanoseconds = 220000000;
    capture.observe(300ms, 300ms, input);
    input.coverage.omitted = 0;
    capture.observe(400ms, 400ms, input);
    tasks[0].cpuNanoseconds = 270000000;
    capture.observe(500ms, 500ms, input);
    if (std::isfinite(find(history, 2, 30)->cpuCores) || std::isfinite(find(history, 3, 30)->cpuCores) ||
        find(history, 4, 30)->cpuCores != .5)
        return false;
    input.coverage.source = WorkloadCounterSource::missing;
    input.coverage.processScan = false;
    capture.observe(600ms, 600ms, input);
    input.coverage.source = WorkloadCounterSource::scheduler;
    input.coverage.processScan = true;
    tasks[0].cpuNanoseconds = 5000000;
    capture.observe(700ms, 700ms, input);
    tasks[0].cpuNanoseconds = 105000000;
    capture.observe(800ms, 800ms, input);
    return !std::isfinite(find(history, 6, 30)->cpuCores) && find(history, 7, 30)->cpuCores == 1.;
}
} // namespace
int main() {
    if (!processSwap())
        return 1;
    if (!networkHistory() || !networkWrap() || !networkExit(100ms) || !networkExit(500ms)) {
        std::fputs("Network charges lost their independent timing, scope, coverage, or owner\n", stderr);
        return 1;
    }
    if (!windowsDiskCharges()) {
        std::fputs("Windows process disk charges lost scope, coverage, or lifetime identity\n", stderr);
        return 1;
    }
    if (!incrementalFrames() || !processJoin() || !fastSourceTransitions() || !failedProcfsScan())
        return 1;
    if (!processTransfers(WorkloadCounterSource::bpf) || !processTransfers(WorkloadCounterSource::windows)) {
        std::fputs("Process transfer history lost device or lifetime identity\n", stderr);
        return 1;
    }
    if (!extraDiskLifetimes())
        return 1;
    if (!independentServiceIntervals())
        return 1;
    if (!lateInvocation())
        return 1;
    if (!exitedInvocation())
        return 1;
    if (!independentGpuActivity() || !delayedDeviceObservations())
        return 1;
    if (!schedulerContinuity())
        return 1;
    AttributionCapture capture(100);
    std::vector processes{proc(30, 21, "cc-we-have-never-seen"),
                          proc(10, 1, "sh"),
                          proc(20, 10, "cmake"),
                          proc(21, 20, "ninja"),
                          proc(40, 10, "cmake"),
                          proc(41, 40, "ninja"),
                          proc(42, 41, "clang++"),
                          proc(50, 10, "clang++"),
                          proc(70, 1, "index", "/system.slice/documents.service")};
    processes[0].group = processes[0].key.pid; // A build runner gives each command a private process group.
    std::vector<CgroupObservation> groups{{3, 2, "/jobs.service/workers", 500, ProcessIo{200, 80}},
                                          {1, 0, "/", 1000, ProcessIo{1000, 1000}},
                                          {2, 1, "/jobs.service", 700, std::nullopt}};
    AttributionInput in{processes, {.processScan = true}};
    ServiceAttributionInput service{groups, {.groupScan = true}, DiskStamp{1, 1}};
    const auto observe = [&](Milliseconds time) {
        capture.observe(time, time, in);
        capture.observeServices(time, time, service);
    };
    GpuClientScan gpu;
    gpu[0].memoryAvailable = true;
    gpu[0].clients.push_back({30, noReading, 2048});
    in.gpuClients = &gpu;
    observe(0s);
    processes[0].cpuTicks += 200;
    processes[6].cpuTicks += 100;
    groups[0].cpuMicros = 1000500;
    groups[0].deviceIo = ProcessIo{4200, 80};
    groups[1].cpuMicros = 4001000;
    groups[1].deviceIo = ProcessIo{17000, 1000};
    groups[2].cpuMicros = 3000700;
    observe(4s);
    const auto& h = capture.history();
    const auto* unknown = find(h, 1, 30);
    const auto* other = find(h, 1, 42);
    if (!unknown || !other || unknown->cpuCores != .5 || other->cpuCores != .25 || unknown->residentBytes != 4096)
        return 1;
    const auto ref = h.metadata(unknown->subject).ref;
    if (h.frame(1).devices.size() != 1 || h.frame(1).devices.front().list.count != 1 ||
        h.frame(1).devices.front().list.ranked[0].subject != ref)
        return 1;
    const auto& identity = h.metadata(ref.slot);
    const auto originalLane = identity.lane;
    if (identity.name() != "cc-we-have-never-seen" || h.metadata(identity.parent).name() != "ninja" ||
        h.metadata(identity.lane).process.pid != 20 || h.metadata(h.metadata(other->subject).lane).process.pid != 40 ||
        h.metadata(find(h, 1, 50)->subject).lane != find(h, 1, 50)->subject ||
        h.metadata(find(h, 1, 70)->subject).unit() != "documents.service")
        return 1;
    const auto* root = find(h, 1, 1, true);
    const auto* unit = find(h, 1, 2, true);
    const auto* child = find(h, 1, 3, true);
    if (!root || !unit || !child || root->cpuCores != .25 || unit->cpuCores != .5 || child->cpuCores != .25 ||
        root->readRate != 3000 || child->readRate != 1000 || std::isfinite(unit->readRate))
        return 1;
    const auto saved = h;
    processes[0].parent = 1;
    observe(8s);
    if (!h.metadata(ref.slot).reparented || h.metadata(ref.slot).lane != originalLane)
        return 1;
    processes[0].key.started = 123456;
    processes[0].executable = "/opt/new-tool";
    service.disk = DiskStamp{1, 2};
    observe(12s);
    const auto* recycled = find(h, 3, 30);
    if (h.frame(3).devices.size() != 1 || h.frame(3).devices.front().list.measured)
        return 1;
    if (!recycled || h.metadata(recycled->subject).ref == ref || std::isfinite(recycled->cpuCores) ||
        std::isfinite(find(h, 3, 3, true)->readRate) || !h.contains(ref))
        return 1;
    processes[0].arguments.assign(4096, 'z');
    observe(16s);
    const auto& clipped = h.metadata(find(h, 4, 30)->subject);
    if (!clipped.argumentsClipped || clipped.arguments.size() != 384)
        return 1;
    in.processes = {};
    service.groups = {};
    for (int tick = 5; tick <= 81; ++tick)
        observe(tick * 4s);
    if (h.contains(ref) || !saved.contains(ref) || saved.metadata(ref.slot).reparented ||
        saved.metadata(ref.slot).executable != "/opt/bin/cc-we-have-never-seen")
        return 1;
    // Reuse a catalog slot after five minutes. A previously selected handle must expire.
    in.processes = processes;
    observe(328s);
    if (h.contains(ref) || !saved.contains(ref))
        return 1;
}
