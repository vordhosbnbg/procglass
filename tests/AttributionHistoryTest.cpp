#include "collect/linux/AttributionCapture.hpp"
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
    for (const auto& v : h.frame(frame).samples) {
        const auto& meta = h.metadata(v.subject);
        if (group ? meta.kind == SubjectKind::cgroup && meta.groupId == pid
                  : meta.kind == SubjectKind::process && meta.process.pid == pid)
            return &v;
    }
    return nullptr;
}
bool extraDiskLifetimes() {
    AttributionCapture capture(100);
    std::array groups{CgroupObservation{42, 0, "/parent.service", {}, {}, {{3, {0, 0}}}},
                      CgroupObservation{43, 42, "/parent.service/worker.scope", {}, {}, {{3, {0, 0}}}}};
    std::array devices{TrackedDisk{3, 73, 1}};
    TrackingSources continuous;
    continuous.disks.set(3);
    AttributionInput input{{}, groups, {.groupScan = true}, {}, nullptr, &continuous, devices};
    for (int tick = 0; tick <= 6; ++tick) {
        groups[0].otherDisks[0].io.readBytes += 4000;
        groups[1].otherDisks[0].io.readBytes += 3000;
        if (tick == 2)
            ++devices[0].generation;
        continuous.disks[3] = tick != 4;
        capture.observe(tick * 4s, tick * 4s, input);
        const auto& frame = capture.history().frame(tick);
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
} // namespace
int main() {
    if (!fastSourceTransitions())
        return 1;
    if (!extraDiskLifetimes())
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
    AttributionInput in{processes, groups, {.processScan = true, .groupScan = true}, DiskStamp{1, 1}};
    GpuClientScan gpu;
    gpu[0].memoryAvailable = true;
    gpu[0].clients.push_back({30, noReading, 2048});
    in.gpuClients = &gpu;
    capture.observe(0s, 0s, in);
    processes[0].cpuTicks += 200;
    processes[6].cpuTicks += 100;
    groups[0].cpuMicros = 1000500;
    groups[0].deviceIo = ProcessIo{4200, 80};
    groups[1].cpuMicros = 4001000;
    groups[1].deviceIo = ProcessIo{17000, 1000};
    groups[2].cpuMicros = 3000700;
    capture.observe(4s, 4s, in);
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
    capture.observe(8s, 8s, in);
    if (!h.metadata(ref.slot).reparented || h.metadata(ref.slot).lane != originalLane)
        return 1;
    processes[0].key.started = 123456;
    processes[0].executable = "/opt/new-tool";
    in.disk = DiskStamp{1, 2};
    capture.observe(12s, 12s, in);
    const auto* recycled = find(h, 3, 30);
    if (h.frame(3).devices.size() != 1 || h.frame(3).devices.front().list.measured)
        return 1;
    if (!recycled || h.metadata(recycled->subject).ref == ref || std::isfinite(recycled->cpuCores) ||
        std::isfinite(find(h, 3, 3, true)->readRate) || !h.contains(ref))
        return 1;
    processes[0].arguments.assign(4096, 'z');
    capture.observe(16s, 16s, in);
    const auto& clipped = h.metadata(find(h, 4, 30)->subject);
    if (!clipped.argumentsClipped || clipped.arguments.size() != 384)
        return 1;
    in.processes = {};
    in.groups = {};
    for (int tick = 5; tick <= 81; ++tick)
        capture.observe(tick * 4s, tick * 4s, in);
    if (h.contains(ref) || !saved.contains(ref) || saved.metadata(ref.slot).reparented ||
        saved.metadata(ref.slot).executable != "/opt/bin/cc-we-have-never-seen")
        return 1;
    // Reuse a catalog slot after five minutes. A previously selected handle must expire.
    in.processes = processes;
    capture.observe(328s, 328s, in);
    if (h.contains(ref) || !saved.contains(ref))
        return 1;
}
