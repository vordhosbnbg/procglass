#include "core/WorkloadRanking.hpp"
#include "collect/HardwareReplay.hpp"
#include "collect/WorkloadReplay.hpp"
#include "core/WorkloadTracks.hpp"
#include <cmath>
#include <cstdio>

using namespace procglass;
using namespace std::chrono_literals;

bool sameSpans(const WorkloadTracks& a, const WorkloadTracks& b) {
    auto left = a.history().intervals(), right = b.history().intervals();
    if (left[0].size() + left[1].size() != right[0].size() + right[1].size())
        return false;
    for (auto part : left)
        for (const auto& span : part) {
            const auto* expected = b.at(span.begin);
            if (!expected || expected->begin != span.begin || expected->end != span.end)
                return false;
            for (unsigned m = 0; m < span.values.size(); ++m) {
                const auto& x = span.values[m];
                const auto& y = expected->values[m];
                if (x.sum != y.sum || x.reported != y.reported || x.expected != y.expected)
                    return false;
            }
        }
    return true;
}

bool delayedPublication() {
    WorkloadHistory writer, reader;
    SubjectSlot process{};
    for (int i = 0; i < 100; ++i) {
        writer.beginFrame(i * 4s, (i + 1) * 4s);
        if (!i)
            process = writer.create(SubjectKind::process, noSubject, LaneBoundary::root);
        writer.record({process, double(i), 0, 1, 100});
        if (!i && writer.publishTo(reader) != 1)
            return false;
    }
    if (!reader.at(1s) || writer.at(1s) || writer.publishTo(reader) != writer.frameCount())
        return false;
    auto latest = reader.at(399s);
    if (!latest || latest->samples.front().cpuCores != 99 || reader.at(1s))
        return false;
    writer.record({process, 100., 0, 1, 100});
    writer.record({Resource::disk, 0, {}});
    writer.coverage().missedProcesses = 3;
    if (writer.publishTo(reader) != 1)
        return false;
    latest = reader.at(399s);
    if (latest->samples.size() != 2 || latest->devices.size() != 1 || latest->coverage.missedProcesses != 3)
        return false;
    reader.record({process, 77., 0, 1, 100});
    writer.record({process, 44., 0, 1, 100});
    return writer.publishTo(reader) == 3 && reader.at(399s)->samples.back().cpuCores == 44;
}

bool delayedClientPublication() {
    WorkloadHistory writer(1), reader;
    writer.beginFrame(0s, 1s);
    const auto task = writer.create(SubjectKind::process, noSubject, LaneBoundary::root);
    writer.record({task, 1.});
    const auto ref = writer.metadata(task).ref;
    std::array<DeviceClientValue, 16> values;
    values.fill({20, task, .5});
    for (unsigned point = 1; point <= 1300; ++point) {
        if (!writer.recordClients(Resource::gpu, 0, point * 100ms, values, true, true))
            return false;
        if (point == 4) {
            writer.publishTo(reader);
            writer.beginFrame(1s, 2s);
        }
    }
    if (!writer.contains(ref) || !reader.deviceAt(Resource::gpu, 0, 0ms, 500ms) ||
        writer.deviceAt(Resource::gpu, 0, 0ms, 500ms) ||
        writer.recordClients(Resource::gpu, 0, 130s, values, true, true))
        return false;
    writer.publishTo(reader);
    const auto* latest = reader.deviceAt(Resource::gpu, 0, 129950ms, 130050ms);
    if (!latest || latest->count != values.size() || reader.clients(Resource::gpu, 0, *latest)[0][0].subject != task)
        return false;
    writer.advance(431s);
    return !writer.contains(ref) && reader.contains(ref) && !writer.deviceAt(Resource::gpu, 0, 129s, 131s);
}

bool deviceGenerations() {
    WorkloadHistory writer, saved;
    writer.beginFrame(0ms, 1s);
    writer.coverage().source = WorkloadCounterSource::windows;
    const auto task = writer.create(SubjectKind::process, noSubject, LaneBoundary::root);
    writer.record(WorkSample{task});
    std::array first{DeviceClientValue{10, task, 32}};
    std::array second{DeviceClientValue{10, task, 64}};
    if (!writer.recordClients(Resource::vram, 0, 400ms, first, true, true) ||
        !writer.recordClients(Resource::vram, 1, 400ms, second, true, true) ||
        !writer.recordClients(Resource::gpu, 0, 400ms, {}, true, true))
        return false;
    writer.publishTo(saved);
    const auto* memory = saved.deviceAt(Resource::vram, 0, 400ms, 401ms);
    const auto* idle = saved.deviceAt(Resource::gpu, 0, 400ms, 401ms);
    if (!memory || !idle)
        return false;
    HoverContributors hover;
    const ContributorScope a{.resource = Resource::vram, .device = 0};
    const ContributorScope b{.resource = Resource::vram, .device = 1};
    if (hover.prepareDevice(writer, *memory, a).ranked[0].amount != 32 ||
        hover.prepareDevice(writer, *memory, b).measured || hover.prepareDevice(writer, *idle, a).measured ||
        !writer.clients(Resource::vram, 1, *memory)[0].empty() ||
        !writer.clients(Resource::gpu, GpuPercentages::capacity, *memory)[0].empty())
        return false;
    writer.endClientGeneration(1s);
    if (!writer.recordClients(Resource::vram, 0, 1100ms, second, true, true))
        return false;
    const auto* before = writer.deviceObservation(Resource::vram, 0, 999ms).reading;
    const auto* gap = writer.deviceObservation(Resource::vram, 0, 1s).reading;
    const auto* after = writer.deviceObservation(Resource::vram, 0, 1100ms).reading;
    if (!before || !gap || !after || *before != *memory || gap->available ||
        hover.prepareDevice(writer, *after, a).ranked[0].amount != 64)
        return false;
    // A replacement session may reuse times and offsets. Only a reader of
    // the original generation can still rank the previously retained frame.
    WorkloadHistory replacement;
    if (!replacement.recordClients(Resource::vram, 0, 400ms, second, true, true))
        return false;
    replacement.publishTo(writer);
    return !writer.contains(Resource::vram, 0, *memory) && !hover.prepareDevice(writer, *memory, a).measured &&
           hover.prepareDevice(saved, *memory, a).ranked[0].amount == 32;
}

template <unsigned Clients> bool windowsClientBudget(Milliseconds period) {
    const auto intervals = static_cast<unsigned>(WorkloadHistory::retention / period);
    WorkloadHistory writer(intervals + 1), held, reader;
    writer.beginFrame(0ms, period);
    writer.coverage().source = WorkloadCounterSource::windows;
    std::array<DeviceClientValue, Clients> clients;
    for (unsigned i = 0; i < clients.size(); ++i) {
        const auto task = writer.create(SubjectKind::process, noSubject, LaneBoundary::root);
        writer.metadata(task).process = {100 + i, 1};
        writer.record(WorkSample{task});
        clients[i] = {100 + i, task, 0};
    }
    const auto worker = writer.metadata(clients.front().subject).ref;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < intervals; ++i) {
        for (auto& client : clients)
            client.amount = double(i * 1000 + client.pid);
        if (!writer.recordClients(Resource::vram, 0, (i + 1) * period, clients, true, true))
            return false;
        if (i == 9)
            writer.publishTo(held);
    }
    writer.publishTo(reader);
    const auto elapsed = std::chrono::duration_cast<Microseconds>(std::chrono::steady_clock::now() - start);
    unsigned retained{};
    for (unsigned i = 0; i < intervals; ++i) {
        const auto time = (i + 1) * period;
        const auto* frame = reader.deviceAt(Resource::vram, 0, time, time + 1us);
        if (!frame)
            continue;
        if (frame->begin != time || frame->count != clients.size() || !frame->complete)
            return false;
        for (const auto part : reader.clients(Resource::vram, 0, *frame))
            for (const auto& client : part) {
                if (client.amount != double(i * 1000 + client.pid) ||
                    reader.metadata(client.subject).process.pid != client.pid)
                    return false;
                ++retained;
            }
    }
    std::printf("VRAM period=%lld ms retained=%u/%zu append and two publications=%lld us\n",
                static_cast<long long>(period.count()), retained, intervals * clients.size(),
                static_cast<long long>(elapsed.count()));
    if (retained != intervals * clients.size())
        return false;
    // Force value eviction well before the time limit. Crossing a physical
    // wrap must never expose part of an old client list or overwrite a reader.
    std::array<DeviceClientValue, 2048> burst;
    burst.fill(clients.front());
    for (unsigned i = 1; i <= 48; ++i) {
        burst.front().amount = 10000000 + i;
        if (!writer.recordClients(Resource::vram, 0, 300s + i * 1ms, burst, true, true))
            return false;
    }
    if (writer.deviceAt(Resource::vram, 0, 299s, 300002ms) || !held.contains(worker) ||
        !held.deviceAt(Resource::vram, 0, period, period + 1ms))
        return false;
    writer.publishTo(reader);
    const auto* stale = held.deviceAt(Resource::vram, 0, period, period + 1ms);
    if (!stale || reader.contains(Resource::vram, 0, *stale) || !reader.clients(Resource::vram, 0, *stale)[0].empty())
        return false;
    const auto* latest = reader.deviceAt(Resource::vram, 0, 300048ms, 300049ms);
    if (!latest || latest->count != burst.size() || reader.clients(Resource::vram, 0, *latest)[0][0].amount != 10000048)
        return false;
    writer.advance(601s);
    const auto* first = held.deviceAt(Resource::vram, 0, period, period + 1ms);
    return !writer.contains(worker) && reader.contains(worker) && held.contains(worker) && first &&
           held.clients(Resource::vram, 0, *first)[0][0].amount == 100;
}

bool expandProcessHistory() {
    WorkloadHistory writer(4), reader, held;
    WorkloadTracks tracks;
    writer.reserveProcessSamples(3);
    SubjectSlot task{};
    std::array<DeviceClientValue, 1800> memory;
    const auto append = [&](unsigned i) {
        writer.beginFrame(i * 500ms, (i + 1) * 500ms);
        writer.coverage().source = WorkloadCounterSource::windows;
        if (!i)
            task = writer.create(SubjectKind::process, noSubject, LaneBoundary::root);
        writer.record({task, double(i)});
        if (i >= 7)
            return true;
        memory.fill({20, task, double(i)});
        return writer.recordClients(Resource::vram, 0, (i + 1) * 500ms, memory, true, true);
    };
    for (unsigned i = 0; i < 7; ++i)
        if (!append(i))
            return false;
    writer.publishTo(reader);
    writer.publishTo(held);
    const auto ref = held.metadata(task).ref;
    tracks.prepare(reader, ref);
    // Both the process slots and the 8,192-value VRAM store have wrapped.
    writer.ensureProcessFrames(WorkloadHistory::fastFrameLimit + 1);
    const auto id = writer.publicationId();
    writer.ensureProcessFrames(601);
    if (writer.publicationId() != id || id == held.publicationId() ||
        writer.frameCapacity() != WorkloadHistory::fastFrameLimit)
        return false;
    for (unsigned i = 7; i < 12; ++i)
        if (!append(i))
            return false;
    writer.publishTo(reader);
    tracks.prepare(reader, ref);
    if (held.frameCount() != 4 || held.frameCapacity() != 4 || held.at(4s) || reader.frameCount() != 9 ||
        reader.frame(0).begin != 1500ms || !reader.contains(ref) || !tracks.at(1500ms) || !tracks.at(5900ms))
        return false;
    for (unsigned i = 3; i < 12; ++i) {
        const auto& frame = reader.frame(i - 3);
        if (frame.samples.front().cpuCores != i || frame.samples.capacity() < 3)
            return false;
        if (i >= 7)
            continue;
        const auto at = (i + 1) * 500ms;
        const auto* clients = reader.deviceAt(Resource::vram, 0, at, at + 1ms);
        if (!clients || clients->count != memory.size())
            return false;
        for (auto part : reader.clients(Resource::vram, 0, *clients))
            for (const auto& client : part)
                if (client.amount != i || client.subject != task)
                    return false;
    }
    writer.advance(307s);
    return !writer.contains(ref) && held.contains(ref) && reader.contains(ref);
}

bool incrementalTracks() {
    WorkloadHistory producer, published;
    WorkloadTracks live;
    SubjectSlot job{}, member{}, unit{}, child{};
    Milliseconds time{};
    for (int i = 0; i < 240; ++i) {
        const auto begin = time + (i % 17 == 0 ? 370ms : 0ms);
        time = begin + (i % 11 == 0 ? 4500ms : 3300ms);
        producer.beginFrame(begin, time);
        if (!i) {
            job = producer.create(SubjectKind::process, noSubject, LaneBoundary::root);
            member = producer.create(SubjectKind::process, job, LaneBoundary::inherited);
        }
        producer.record({job, (i % 7) / 8., 3, 7, 1300});
        producer.record({member, i % 4 == 0 ? noReading : .25, 5, 11, 2200});
        if (i % 21 == 0) {
            auto transient = producer.create(SubjectKind::process, job, LaneBoundary::inherited);
            producer.record({transient, .9, 1, 1, 100});
        }
        producer.beginFrame(begin, time, SubjectKind::cgroup);
        if (!i) {
            unit = producer.create(SubjectKind::cgroup, noSubject, LaneBoundary::unit);
            producer.metadata(unit).cgroup = "/compile.service";
            child = producer.create(SubjectKind::cgroup, unit, LaneBoundary::inherited);
            producer.metadata(child).cgroup = "/compile.service/workers";
        }
        producer.record({unit, i % 11 == 0 ? noReading : .75, 4, 9, noReading});
        producer.record({child, .125, 1, 2, noReading});
        const auto copied = producer.publishTo(published);
        if (copied != producer.frame(producer.frameCount() - 1).samples.size() + 2 ||
            producer.publishTo(published) != 0 || published.frame(0).samples.data() == producer.frame(0).samples.data())
            return false;
        const auto lane = published.metadata(job).ref;
        const auto visits = live.prepare(published, lane);
        if (visits != published.frame(published.frameCount() - 1).samples.size() || live.prepare(published, lane))
            return false;
        WorkloadTracks reference;
        reference.prepare(published, lane);
        if (!sameSpans(live, reference))
            return false;
    }
    const auto unitRef = producer.metadata(unit).ref;
    live.prepare(producer, unitRef);
    // Changing the unit boundary of a retained subject invalidates its historical lane sums.
    producer.metadata(child).cgroup = "/compile.service/child.scope";
    producer.beginFrame(time, time + 4s, SubjectKind::cgroup);
    producer.record({unit, .5, 1, 2, noReading});
    producer.record({child, .25, 3, 4, noReading});
    if (live.prepare(producer, unitRef) <= 2)
        return false;
    WorkloadTracks reference;
    reference.prepare(producer, unitRef);
    if (!sameSpans(live, reference))
        return false;
    // Forks can edit an already published scan at identical timestamps and observation counts.
    WorkloadHistory a = producer, b = producer;
    a.record({unit, 1., 2, 1, noReading});
    b.record({unit, 3., 2, 1, noReading});
    live.prepare(a, unitRef);
    live.prepare(b, unitRef);
    reference.prepare(b, unitRef);
    const auto* tail = live.at(time + 1ms);
    return tail && (*tail)[WorkMetric::cpu].sum == 3.5 && sameSpans(live, reference);
}

bool memoryRanks() {
    WorkloadHistory work;
    HardwareHistory hardware(8);
    work.beginFrame(0s, 2s);
    work.coverage().processScan = true;
    const auto a = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    const auto b = work.create(SubjectKind::process, noSubject, LaneBoundary::root);
    const auto child = work.create(SubjectKind::process, b, LaneBoundary::inherited);
    const auto record = [&](SubjectSlot slot, double rss, unsigned swap) {
        WorkSample sample{slot, noReading, noReading, noReading, rss};
        sample.setSwapBytes(swap);
        work.record(sample);
    };
    record(a, 4096, 0);
    record(b, 1024, 1024);
    record(child, 512, 2048);
    work.beginFrame(2s, 3s);
    work.coverage().processScan = true;
    work.record({a, noReading, noReading, noReading, 2048});
    work.record({b, noReading, noReading, noReading, 4096});
    work.beginFrame(4s, 6s);
    work.coverage().processScan = true;
    work.coverage().source = WorkloadCounterSource::bpf;
    record(a, 2048, 1024);
    record(b, 1024, 0);
    HoverContributors hover;
    const auto& frame = work.frame(0);
    ContributorScope scope{Resource::memory};
    if (hover.prepare(work, frame, scope).ranked[0].subject.slot != a)
        return false;
    scope.memory = MemoryMetric::swap;
    const auto& ranked = hover.prepare(work, frame, scope);
    if (ranked.count != 1 || ranked.ranked[0].subject.slot != b || ranked.ranked[0].amount != 3072 ||
        hover.memory().value(b, MemoryMetric::resident) != 1536 || hover.memory().value(a, MemoryMetric::swap) != 0)
        return false;
    WorkloadTracks tracks;
    tracks.prepare(work, work.metadata(b).ref);
    if (!tracks.at(1s) || (*tracks.at(1s))[WorkMetric::swap].sum != 3072 ||
        (*tracks.at(1s))[WorkMetric::swap].reported != 2 || (*tracks.at(2s))[WorkMetric::swap].reported ||
        !(*tracks.at(5s))[WorkMetric::swap].reported || (*tracks.at(5s))[WorkMetric::swap].sum != 0)
        return false;
    tracks.prepare(work, work.metadata(b).ref, work.metadata(child).ref);
    if (!tracks.at(1s) || (*tracks.at(1s))[WorkMetric::swap].sum != 2048)
        return false;
    scope.lane = work.metadata(b).ref;
    if (hover.prepare(work, frame, scope).ranked[0].subject.slot != child)
        return false;
    WorkloadRanking selection;
    selection.prepare(work, hardware, 6s, 1s, 6s, Resource::memory, primaryIoDevice, IoScope::device, CpuMetric::time,
                      MemoryMetric::swap);
    if (!selection.partial() || selection.observed() != 3s || !selection.memory().estimated() ||
        selection.rows().size() != 2 || selection.rows().front().subject.slot != b ||
        selection.rows().front().amount != 1024 || selection.memory().value(b, MemoryMetric::resident) != 1920)
        return false;
    selection.prepare(work, hardware, 6s, 1s, 6s, Resource::memory);
    return selection.observed() == 4s && selection.rows().front().subject.slot == a &&
           selection.rows().front().amount == 2560;
}

int main() {
    if (!memoryRanks())
        return 1;
    const bool fast = windowsClientBudget<19>(100ms) && windowsClientBudget<32>(100ms);
    const bool normal = windowsClientBudget<19>(500ms) && windowsClientBudget<32>(500ms);
    if (!fast || !normal || !deviceGenerations() || !expandProcessHistory())
        return 1;
    if (!incrementalTracks() || !delayedPublication() || !delayedClientPublication())
        return 1;
    WorkloadReplay fixture;
    HardwareHistory hardware(60);
    for (unsigned t = 0; t <= 40; ++t) {
        const auto counters = replayHardware(t);
        if (t) {
            auto interval = hardwareInterval((t - 1) * 1s, t * 1s, replayHardware(t - 1), counters);
            interval.measured[Metric::cores] = .5;
            if (!hardware.append(interval))
                return 1;
        }
        fixture.observe(t * 1s, 50 * t, counters);
    }
    const auto& work = fixture.history();
    WorkloadRanking ranking;
    ranking.prepare(work, hardware, 40s, 1s, 9s, Resource::cpu);
    if (ranking.rows().size() != 20 || std::abs(ranking.attributed() - 3.16) > 1e-8 || ranking.machine() != 4 ||
        ranking.observed() != 8s)
        return 1;
    const auto build = ranking.rows().front();
    if (work.metadata(build.subject.slot).name() != "cmake" || std::abs(build.amount - 2.4) > 1e-8)
        return 1;
    ranking.prepare(work, hardware, 40s, 1s, 9s, Resource::disk);
    if (ranking.rows().size() != 20 || work.metadata(ranking.rows().front().subject.slot).unit() != "job-02.scope" ||
        ranking.rows().front().subject == build.subject || !(ranking.attributed() < ranking.machine()))
        return 1;
    const auto unit = ranking.rows().front().subject;
    WorkloadTracks tracks;
    tracks.prepare(work, build.subject);
    const auto* active = tracks.at(10s);
    const auto* joined = tracks.at(7s);
    if (!active || !joined || active->begin != 8s || active->end != 12s ||
        std::abs((*active)[WorkMetric::cpu].sum - .3) > 1e-8 || (*active)[WorkMetric::cpu].reported != 4 ||
        (*joined)[WorkMetric::cpu].reported != 3 || (*joined)[WorkMetric::cpu].expected != 4 ||
        (*active)[WorkMetric::reads].expected != 1 || tracks.groups().size() != 2)
        return 1;
    SubjectRef worker;
    for (const auto& group : tracks.groups()) {
        if (group.count != 3)
            continue;
        for (unsigned i = 0; i < group.count; ++i) {
            const auto& m = work.metadata(tracks.memberAt(group.first + i));
            if (m.process.pid == 103)
                worker = m.ref;
        }
    }
    if (!worker.serial)
        return 1;
    HoverContributors hover;
    const auto* burst = work.at(10s);
    const auto* diffuse = work.at(27s);
    const auto* service = work.at(10s, SubjectKind::cgroup);
    if (!burst || !diffuse || !service || burst->begin != 8s || burst->end != 12s || work.at(12s)->begin != 12s ||
        work.at(40s))
        return 1;
    const auto& cpu = hover.prepare(work, *burst, {Resource::cpu});
    for (unsigned count = 0; count <= 3; ++count)
        if (!cpu.measured || cpu.rows(count).size() != count ||
            (count && (cpu.rows(count)[0].subject != build.subject || std::abs(cpu.rows(count)[0].amount - .3) > 1e-8)))
            return 1;
    const auto evenlyShared = hover.prepare(work, *diffuse, {Resource::cpu}).rows(3);
    if (evenlyShared.size() != 3 || !(evenlyShared[0].subject.serial < evenlyShared[1].subject.serial) ||
        std::abs(evenlyShared[0].amount - .02) > 1e-8)
        return 1;
    const auto io = hover.prepare(work, *service, {Resource::disk}).rows(1);
    if (io.size() != 1 || io.front().subject != unit)
        return 1;
    const auto workerCpu = hover.prepare(work, *burst, {Resource::cpu, build.subject, worker}).rows(3);
    if (workerCpu.size() != 1 || workerCpu.front().subject != worker ||
        std::abs(workerCpu.front().amount - .075) > 1e-8)
        return 1;
    if (hover.prepare(work, *diffuse, {Resource::cpu, build.subject, worker}).measured)
        return 1;
    const auto taskIo = hover.prepare(work, *burst, {Resource::disk, build.subject}).rows(3);
    if (taskIo.size() != 1 || taskIo.front().subject != build.subject)
        return 1;
    const auto gpu = [&](Milliseconds t, Resource r, unsigned adapter) {
        return hover.prepare(work, *work.at(t), {r, {}, {}, adapter});
    };
    const auto integrated = gpu(2s, Resource::gpu, 0), discrete = gpu(2s, Resource::gpu, 1);
    const auto used = gpu(10s, Resource::vram, 1);
    if (integrated.count != 1 || discrete.count != 1 || used.count != 1 ||
        work.metadata(integrated.ranked[0].subject.slot).process.pid != 100 ||
        work.metadata(discrete.ranked[0].subject.slot).process.pid != 104 ||
        std::abs(integrated.ranked[0].amount - .60) > 1e-8 || used.ranked[0].amount != 4.5 * 1024 * 1024 * 1024 ||
        gpu(14s, Resource::gpu, 1).measured || !gpu(10s, Resource::gpu, 0).measured ||
        gpu(10s, Resource::gpu, 0).count || gpu(2s, Resource::vram, 7).measured)
        return 1;
    const auto extraDisk = hover.prepare(work, *service, {Resource::disk, {}, {}, 1});
    if (extraDisk.count != 3 || work.metadata(extraDisk.ranked[0].subject.slot).unit() != "job-03.scope" ||
        std::abs(extraDisk.ranked[0].amount - (2 * 1024 * 1024 * .65)) > 1)
        return 1;
    WorkloadHistory bursts;
    bursts.beginFrame(0s, 4s);
    const auto a = bursts.create(SubjectKind::process, noSubject, LaneBoundary::root);
    const auto b = bursts.create(SubjectKind::process, noSubject, LaneBoundary::root);
    bursts.record({a, 2.0});
    bursts.record({b, .25});
    bursts.beginFrame(4s, 8s);
    bursts.record({a, .25});
    bursts.record({b, 1.5});
    bursts.beginFrame(12s, 16s);
    if (hover.prepare(bursts, *bursts.at(3999ms), {Resource::cpu}).ranked[0].subject.slot != a ||
        hover.prepare(bursts, *bursts.at(4s), {Resource::cpu}).ranked[0].subject.slot != b || bursts.at(8s) ||
        bursts.at(11999ms) || !bursts.at(12s))
        return 1;
    tracks.prepare(work, build.subject, worker);
    if (!tracks.at(10s) || std::abs((*tracks.at(10s))[WorkMetric::cpu].sum - .075) > 1e-8 ||
        (*tracks.at(7s))[WorkMetric::cpu].reported || (*tracks.at(14s))[WorkMetric::cpu].expected || tracks.at(40s))
        return 1;
    tracks.prepare(work, unit);
    if (!tracks.at(10s) || (*tracks.at(10s))[WorkMetric::reads].reported != 1 ||
        (*tracks.at(10s))[WorkMetric::resident].reported || (*tracks.at(10s))[WorkMetric::cpu].sum <= 0)
        return 1;
    tracks.prepare(work, unit, worker);
    if (!tracks.history().intervals()[0].empty())
        return 1;
    ranking.prepare(work, hardware, 40s, 21s, 39s, Resource::cpu);
    if (ranking.rows().size() != 20 || ranking.machine() != 9)
        return 1;
    for (const auto& row : ranking.rows())
        if (std::abs(row.amount - .36) > 1e-8)
            return 1;
    ranking.prepare(work, hardware, 40s, 27s, 27s, Resource::cpu);
    if (ranking.begin() != 24s || ranking.end() != 28s || ranking.machine() != 2 || !work.contains(build.subject))
        return 1;
    ranking.prepare(work, hardware, 40s, 21s, 39s, Resource::memory);
    if (ranking.rows().size() != 21 || std::isfinite(ranking.machine()) ||
        std::abs(ranking.rows().front().amount - (644. * 3 + 12. * 15) / 18 * 1024 * 1024) > 1e-6)
        return 1;
    ranking.prepare(work, hardware, 40s, 21s, 39s, Resource::network);
    if (!ranking.rows().empty() || std::isfinite(ranking.machine()))
        return 1;
    // Reusing the replay worker's PID must leave the earlier trace and lifetime inspectable.
    for (unsigned t = 41; t <= 56; ++t)
        fixture.observe(t * 1s, 50 * t, replayHardware(t));
    tracks.prepare(work, build.subject, worker);
    if (!work.contains(worker) || (*tracks.at(10s))[WorkMetric::cpu].reported != 1 ||
        (*tracks.at(50s))[WorkMetric::cpu].expected || work.metadata(worker.slot).last != 12s)
        return 1;
}
