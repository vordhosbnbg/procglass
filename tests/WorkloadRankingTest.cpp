#include "core/WorkloadRanking.hpp"
#include "collect/linux/HardwareReplay.hpp"
#include "collect/linux/WorkloadReplay.hpp"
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
}
