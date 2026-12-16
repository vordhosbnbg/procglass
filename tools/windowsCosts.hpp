#pragma once
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/Recorder.hpp"
#include <chrono>
#include <cstdio>
#include <psapi.h>

// Measurements are requested over a private pipe, outside the renderer and
// recorder. Count timer expirations separately from total scheduler wakeups.
namespace costs {
using namespace procglass;
inline bool requireNvidia{};
struct EngineTime {
    Milliseconds begin{}, end{};
    double weighted{}, measured{};
    unsigned windows{};
};
inline void engines(void* context, const WorkloadHistory& work) {
    auto& result = *static_cast<EngineTime*>(context);
    auto at = Microseconds{result.begin};
    while (at < result.end) {
        const auto [frame, next] = work.deviceObservation(Resource::gpu, 0, at);
        if (frame && frame->interval && frame->available && frame->end > result.begin && frame->begin < result.end) {
            for (auto part : work.clients(Resource::gpu, 0, *frame))
                for (const auto& client : part)
                    if (client.pid == GetCurrentProcessId()) {
                        const auto overlap = std::min(frame->end, Microseconds{result.end}) -
                                             std::max(frame->begin, Microseconds{result.begin});
                        result.measured += static_cast<double>(overlap.count());
                        result.weighted += client.amount * overlap.count();
                        ++result.windows;
                    }
        }
        if (!next)
            break;
        at = next->begin;
    }
}
inline bool sample(int command, windows::Recorder& recorder, std::uint64_t frames, bool visible, bool renderer) {
    if (command != '?' && command != 'p')
        return false;
    static Milliseconds previous{};
    const auto now = recorder.elapsed();
    const auto stats = recorder.statistics();
#ifdef PROCGLASS_WINDOWS_NVIDIA
    if (requireNvidia && !stats.nvidiaActive)
        return false;
#endif
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user) ||
        !GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)))
        return false;
    const auto ticks = [](FILETIME t) { return (std::uint64_t{t.dwHighDateTime} << 32) | t.dwLowDateTime; };
    EngineTime gpu{previous, now};
    recorder.inspectWorkloads(&gpu, engines);
    std::printf("%lld %llu %zu %zu %llu %llu %llu %d %d %u %.5f %llu %llu %llu\n", now.count(),
                ticks(kernel) + ticks(user), memory.WorkingSetSize, memory.PrivateUsage, stats.timerWakes, stats.scans,
                frames, visible, renderer, gpu.windows, gpu.measured > 0 ? 100 * gpu.weighted / gpu.measured : -1.,
                stats.pathBatches, stats.gpuBatches, stats.gpuOverruns);
    std::fflush(stdout);
    previous = now;
    return true;
}
inline int sampler(bool fast) {
    auto recorder = windows::Recorder::start(true, {}, {}, fast);
    if (!recorder)
        return 1;
#ifdef PROCGLASS_WINDOWS_NVIDIA
    if (requireNvidia)
        (*recorder)->setNvidiaCounters(true);
#endif
    std::unique_ptr<CpuSnapshot> snapshot;
    std::unique_ptr<WorkloadHistory> work;
    for (;;) {
        const auto command = std::getchar();
        if (command == 'p') {
            snapshot = std::make_unique<CpuSnapshot>();
            work = std::make_unique<WorkloadHistory>();
            if (!(*recorder)->readLatest(*snapshot, true, work.get()))
                return 1;
        }
        if (!sample(command, **recorder, 0, false, false))
            return command == 'q' ? 0 : 1;
    }
}
} // namespace costs
