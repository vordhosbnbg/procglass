#include "collect/windows/Recorder.hpp"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <string_view>

// Keep the main thread asleep during timing. Publish the entire archive once, after stdin closes.
int main(int argc, char** argv) {
    using namespace procglass;
    using namespace std::chrono_literals;
    const std::string_view prefix = argc == 2 ? argv[1] : "";
    auto recorder = windows::Recorder::start(true);
    if (!recorder) {
        std::fprintf(stderr, "%s\n", recorder.error().c_str());
        return 1;
    }
    std::puts("Ready");
    std::fflush(stdout);
    std::getchar();
    CpuSnapshot snapshot;
    WorkloadHistory work(windows::Recorder::processFrames);
    if (!(*recorder)->readLatest(snapshot, true, &work))
        return 1;
    recorder->reset();

    const auto summary = snapshot.history.summarize(0ms, snapshot.end);
    double peakCores{};
    std::size_t matchedFrames{}, peakProcesses{}, peakBuilds{};
    for (std::size_t i = 0; i < work.frameCount(); ++i) {
        const auto& frame = work.frame(i);
        std::size_t processes{};
        std::bitset<WorkloadHistory::catalogLimit> builds;
        double cores{};
        for (const auto& sample : frame.samples) {
            if (!work.metadata(sample.subject).name().starts_with(prefix) || !std::isfinite(sample.cpuCores))
                continue;
            ++processes;
            cores += sample.cpuCores;
            const auto job = work.metadata(sample.subject).lane;
            if (sample.cpuCores > 0 && work.metadata(job).name() == "cmake.exe")
                builds.set(job);
        }
        peakBuilds = std::max(peakBuilds, builds.count());
        matchedFrames += processes != 0;
        peakCores = std::max(peakCores, cores);
        peakProcesses = std::max(peakProcesses, processes);
    }
    std::printf("end_ms=%lld covered_ms=%lld frames=%zu matching_frames=%zu peak_processes=%zu peak_cores=%.2f "
                "concurrent_cmake_jobs=%zu\n",
                static_cast<long long>(snapshot.end.count()), static_cast<long long>(summary.covered.count()),
                work.frameCount(), matchedFrames, peakProcesses, peakCores, peakBuilds);
    return summary.covered > 0ms && matchedFrames ? 0 : 1;
}
