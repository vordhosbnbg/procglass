// Opt-in native sleep test. Observation only. The caller controls sleep and wake.
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/Recorder.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string_view>

namespace {
using namespace procglass;
using namespace std::chrono_literals;

struct Publication {
    CpuSnapshot snapshot;
    WorkloadHistory work;
    explicit Publication(bool fast) : work(windows::Recorder::processFrames(fast)) {}

    unsigned observed(Milliseconds begin, Milliseconds end) const {
        constexpr std::array metrics{Metric::cpu,     Metric::usedRam,  Metric::diskRead, Metric::diskWrite,
                                     Metric::receive, Metric::transmit, Metric::gpuBusy,  Metric::vramUsed};
        unsigned seen{};
        for (auto time = begin; time < end; time += 1ms) {
            for (unsigned i = 0; i < metrics.size(); ++i)
                if (std::isfinite(snapshot.hardware.valueAt(metrics[i], time, 0)))
                    seen |= 1u << i;
#ifdef PROCGLASS_WINDOWS_NVIDIA
            if (std::isfinite(snapshot.hardware.valueAt(Metric::gpuExecution, time, 0)))
                seen |= 1u << 12;
            if (std::isfinite(snapshot.hardware.valueAt(Metric::gpuBandwidth, time, 0)))
                seen |= 1u << 13;
#endif
            if (const auto* row = work.at(time); row && row->coverage.processScan)
                seen |= 1u << 8;
            if (const auto* net = work.network().at(time); net && net->measured)
                seen |= 1u << 9;
            for (const auto resource : {Resource::gpu, Resource::vram})
                if (const auto* frame = work.deviceAt(resource, 0, time, time + 1ms); frame && frame->available)
                    seen |= 1u << (resource == Resource::gpu ? 10 : 11);
        }
        return seen;
    }
};

struct Trial {
    std::unique_ptr<windows::Recorder> recorder;
    Publication held, current;
    Milliseconds period;
    Milliseconds pin{}, before{}, after{};
    unsigned baseline{};
    std::uint64_t id{};

    explicit Trial(bool fast) : held(fast), current(fast), period(windows::Recorder::processPeriod(fast)) {
        auto result = windows::Recorder::start(true, {}, {}, fast);
        if (result)
            recorder = std::move(*result);
    }

    bool prepare() {
        if (!recorder->readLatest(held.snapshot, true, &held.work) || !held.work.frameCount())
            return false;
        const auto& frame = held.work.frame(held.work.frameCount() - 1);
        id = frame.id;
        pin = frame.begin + (frame.end - frame.begin) / 2;
        baseline = held.observed(held.snapshot.end - 4s, held.snapshot.end);
        std::printf("period_ms=%lld baseline=%03x pin_ms=%lld\n", period.count(), baseline, pin.count());
        // Require CPU, RAM, disk, interface and process coverage. Record
        // availability of build-specific process network and GPU sources.
        return (baseline & 0x13f) == 0x13f && held.work.at(pin);
    }

    bool verify() {
        if (!recorder->readLatest(current.snapshot, true, &current.work))
            return false;
        // A poll straddles the transition. Trim the uncertain time at both edges.
        const auto start = before + 1s, end = after - 1s;
        if (end <= start || current.snapshot.end < after + 8s)
            return false;
        const auto gap = current.observed(start, end);
        const auto covered = current.snapshot.history.summarize(start, end).covered;
        const auto resumed = current.observed(after + 2s, current.snapshot.end);
        const auto* old = held.work.at(pin);
        const auto* same = current.work.at(pin);
        const bool retained = old && same && old->id == id && same->id == id && old->begin == same->begin &&
                              old->end == same->end && old->samples.size() == same->samples.size() &&
                              held.snapshot.hardware.at(pin) && current.snapshot.hardware.at(pin);
        std::printf("period_ms=%lld gap_ms=[%lld,%lld) during=%03x cpu_covered_ms=%lld resumed=%03x retained=%d\n",
                    period.count(), start.count(), end.count(), gap, covered.count(), resumed, retained);
        return !gap && covered == 0ms && (resumed & baseline) == baseline && retained;
    }
};
} // namespace

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    const auto mode = std::string_view(argv[1]);
    bool profile{};
#ifdef PROCGLASS_WINDOWS_NVIDIA
    profile = mode == "--observe-nvidia";
#endif
    if (mode != "--observe" && mode != "--baseline" && !profile)
        return 2;
    auto fast = std::make_unique<Trial>(true);
    auto normal = std::make_unique<Trial>(false);
    if (!fast->recorder || !normal->recorder)
        return 1;
#ifdef PROCGLASS_WINDOWS_NVIDIA
    if (profile)
        fast->recorder->setNvidiaCounters(true);
#endif
    Sleep(12000);
    if (!fast->prepare() || !normal->prepare() || (profile && (fast->baseline & 0x3000u) != 0x3000u))
        return 1;
    if (mode == "--baseline")
        return 0;

    // Readers hold their original publications while both producers run.
    windows::CaptureClock clock;
    std::puts("ready");
    std::fflush(stdout);
    while (clock.now().awake < 120s) {
        const auto first = clock.now();
        fast->before = fast->recorder->elapsed();
        normal->before = normal->recorder->elapsed();
        Sleep(100);
        fast->after = fast->recorder->elapsed();
        normal->after = normal->recorder->elapsed();
        const auto last = clock.now();
        const auto boot = last.boot - first.boot, awake = last.awake - first.awake;
        if (boot - awake < 5s)
            continue;
        std::printf("elapsed_ms=%lld awake_ms=%lld suspended_ms=%lld\n", boot.count(), awake.count(),
                    (boot - awake).count());
        Sleep(10000);
#ifdef PROCGLASS_WINDOWS_NVIDIA
        if (profile) {
            const auto stats = fast->recorder->statistics();
            std::printf("at_10s attempts=%llu active=%d\n", stats.nvidiaAttempts, stats.nvidiaActive);
            Sleep(16000);
        }
#endif
        const bool a = fast->verify();
        const bool b = normal->verify();
#ifdef PROCGLASS_WINDOWS_NVIDIA
        if (profile) {
            const auto stats = fast->recorder->statistics();
            const auto before = fast->held.snapshot.end - 3s;
            const auto end = fast->held.snapshot.end - 1s;
            const auto held = fast->held.observed(before, end) & fast->current.observed(before, end) & 0x3000u;
            const auto last = fast->current.snapshot.end;
            const auto fresh = fast->current.observed(last - 1s, last) & 0x3000u;
            std::printf("at_26s attempts=%llu suspends=%llu resumes=%llu active=%d retained_pm=%x fresh_pm=%x\n",
                        stats.nvidiaAttempts, stats.nvidiaSuspends, stats.nvidiaResumes, stats.nvidiaActive, held,
                        fresh);
            if (!stats.nvidiaActive || stats.nvidiaAttempts < 2 || stats.nvidiaAttempts > 3 || held != 0x3000u ||
                fresh != 0x3000u)
                return 1;
        }
#endif
        return a && b ? 0 : 1;
    }
    std::fputs("No sleep of at least five seconds observed\n", stderr);
    return 1;
}
