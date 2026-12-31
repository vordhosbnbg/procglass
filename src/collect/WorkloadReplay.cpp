#include "collect/WorkloadReplay.hpp"
#include <cmath>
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
    p.swapBytes = 0;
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
    describe(tasks_.back(), 103, 100, "clang++", groups_[1].path);
    tasks_.back().residentBytes = 0;
}
void WorkloadReplay::observe(Milliseconds time, std::uint64_t machineBusyTicks, const HardwareReading& hardware,
                             const TrackingSources* sources) {
    using namespace std::chrono_literals;
    if (last_ >= 0ms && time / AttributionCapture::cadence == last_ / AttributionCapture::cadence)
        return;
    if (!hardware.disk)
        return;
    const ProcessIo machine{hardware.disk->read, hardware.disk->written};
    const ProcessIo delta{machine.readBytes - previousIo_.readBytes, machine.writtenBytes - previousIo_.writtenBytes};
    const auto ticks = machineBusyTicks - previousTicks_;
    const bool diffuse = last_ >= 0ms && (last_ / 20s) % 2;
    // A third worker appears at 8 s, shares a measured interval, then exits before the 16 s scan.
    const auto phase = time % 40s;
    const bool extraWorker = phase >= 8s && phase < 16s;
    if (extraWorker && !(last_ >= 0ms && last_ % 40s >= 8s && last_ % 40s < 16s))
        tasks_.back().key.started = static_cast<std::uint64_t>(time.count());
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
        const auto extraTicks =
            i == 0 && extraWorker && last_ >= 0ms && last_ % 40s >= 8s && last_ % 40s < 16s ? ticks * cpuShare / 4 : 0;
        p[2].cpuTicks += ticks * cpuShare - ticks * cpuShare / 2 - extraTicks;
        tasks_.back().cpuTicks += extraTicks;
        increment(*p[0].io, delta, diskShare);
        p[2].swapBytes = (i == 1 ? (phase % 20s >= 5s && phase % 20s < 18s ? 768 : 128) : 4) * 1024 * 1024;
        p[1].residentBytes = (i == 0 && !diffuse ? 640 : 8) * 1024 * 1024;
    }
    for (unsigned i = 0; i < 2; ++i) {
        auto& device = gpuClients_[i];
        const auto busy = hardware.gpu.fraction(i);
        const auto used = hardware.vram[i].used;
        device.busyAvailable = (!sources || sources->gpuBusy[i]) && std::isfinite(busy);
        device.memoryAvailable = (!sources || sources->vram[i]) && used != VramReading::missing;
        device.clients.clear();
        if (device.busyAvailable || device.memoryAvailable)
            device.clients.push_back({i == 0 ? 100u : 104u, device.busyAvailable ? busy * .8 : noReading,
                                      device.memoryAvailable ? used * .75 : noReading});
    }
    TrackedDisk secondDisk;
    std::span<const TrackedDisk> otherDisks;
    if (const auto& disk = hardware.disks[1]; disk && (!sources || sources->disks[1])) {
        secondDisk = {1, disk->identity, disk->generation};
        otherDisks = {&secondDisk, 1};
        const ProcessIo total{disk->read, disk->written};
        for (unsigned i = 0; i < groups_.size(); ++i) {
            groups_[i].otherDisks.resize(1);
            ProcessIo cumulative{};
            increment(cumulative, total, i == 0 ? 100 : (i == 3 ? 65 : 1));
            groups_[i].otherDisks[0] = {1, cumulative};
        }
    }
    capture_.observe(time, time,
                     {std::span(tasks_).first(tasks_.size() - (extraWorker ? 0 : 1)),
                      {.processScan = true},
                      &gpuClients_,
                      sources ? &continuous_ : nullptr});
    capture_.observeServices(time, time,
                             {groups_,
                              {.groupScan = true},
                              DiskStamp{hardware.disk->identity, hardware.disk->generation},
                              sources ? &continuous_ : nullptr,
                              otherDisks,
                              0});
    if (sources)
        continuous_ = *sources;
    last_ = time;
    previousTicks_ = machineBusyTicks;
    previousIo_ = machine;
}
} // namespace procglass
