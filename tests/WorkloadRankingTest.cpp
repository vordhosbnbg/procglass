#include "core/WorkloadRanking.hpp"
#include "collect/linux/HardwareReplay.hpp"
#include "collect/linux/WorkloadReplay.hpp"
#include "core/WorkloadTracks.hpp"
#include <cmath>

using namespace procglass;
using namespace std::chrono_literals;

int main() {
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
    if (!burst || !diffuse || burst->begin != 8s || burst->end != 12s || work.at(12s)->begin != 12s || work.at(40s))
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
    const auto io = hover.prepare(work, *burst, {Resource::disk}).rows(1);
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
    const auto extraDisk = hover.prepare(work, *burst, {Resource::disk, {}, {}, 1});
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
    if (!tracks.spans().empty())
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
