#include "collect/linux/WorkloadReplay.hpp"
#include <cstdio>

namespace procglass {
namespace {
void describe(ProcessObservation& p, unsigned pid, unsigned parent, const char* exe, const std::string& path) {
    p.key = {pid, pid};
    p.parent = parent;
    p.session = p.group = 10;
    p.terminal = 42;
    p.command = exe;
    p.executable = "/usr/bin/" + p.command;
    p.arguments = p.command;
    p.cgroup = path;
    p.io = ProcessIo{};
    p.residentBytes = 2 * 1024 * 1024;
}
void increment(ProcessIo& target, ProcessIo delta, unsigned percent) {
    target.readBytes += delta.readBytes * percent / 100;
    target.writtenBytes += delta.writtenBytes * percent / 100;
}
} // namespace

WorkloadReplay::WorkloadReplay() {
    describe(tasks_[0], 10, 1, "sh", "/terminal.scope");
    groups_[0] = {1, 0, "/", 0, ProcessIo{}};
    for (unsigned i = 0; i < jobs; ++i) {
        char path[80];
        std::snprintf(path, sizeof path, "/jobs.slice/job-%02u.scope", i + 1);
        groups_[i + 1] = {i + 2, 1, path, 0, ProcessIo{}};
        auto* p = &tasks_[1 + 3 * i];
        const auto first = 100 + i * 4;
        describe(p[0], first, 10, i == 0 ? "cmake" : (i == 1 ? "asset-reader" : "batch-job"), path);
        p[0].arguments += " --run " + std::to_string(i + 1);
        for (unsigned j = 1; j <= 2; ++j)
            describe(p[j], first + j, first, i == 0 ? "clang++" : "worker", path);
    }
}
void WorkloadReplay::observe(Milliseconds time, std::uint64_t machineBusyTicks, const HardwareReading& hardware) {
    using namespace std::chrono_literals;
    if (last_ >= 0ms && time / AttributionCapture::cadence == last_ / AttributionCapture::cadence)
        return;
    if (!hardware.disk)
        return;
    const ProcessIo machine{hardware.disk->read * 512, hardware.disk->written * 512};
    const ProcessIo delta{machine.readBytes - previousIo_.readBytes, machine.writtenBytes - previousIo_.writtenBytes};
    const auto ticks = machineBusyTicks - previousTicks_;
    const bool diffuse = last_ >= 0ms && (last_ / 20s) % 2;
    groups_[0].deviceIo = machine;
    groups_[0].cpuMicros = machineBusyTicks * 10000;
    for (unsigned i = 0; i < jobs; ++i) {
        const unsigned cpuShare = diffuse ? 4 : (i == 0 ? 60 : 1);
        const unsigned diskShare = i == 1 ? 55 : 1;
        auto& group = groups_[i + 1];
        *group.cpuMicros += ticks * cpuShare * 100;
        increment(*group.deviceIo, delta, diskShare);
        auto* p = &tasks_[1 + 3 * i];
        p[1].cpuTicks += ticks * cpuShare / 2;
        p[2].cpuTicks += ticks * cpuShare - ticks * cpuShare / 2;
        increment(*p[0].io, delta, diskShare);
        p[1].residentBytes = (i == 0 && !diffuse ? 640 : 8) * 1024 * 1024;
    }
    capture_.observe(time, time,
                     {tasks_,
                      groups_,
                      {.processScan = true, .groupScan = true},
                      DiskStamp{hardware.disk->identity, hardware.disk->generation}});
    last_ = time;
    previousTicks_ = machineBusyTicks;
    previousIo_ = machine;
}
} // namespace procglass
