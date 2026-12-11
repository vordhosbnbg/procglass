#include "collect/AttributionCapture.hpp"
#include <cmath>

using namespace procglass;
using namespace std::chrono_literals;

namespace {
const WorkSample* processAt(const WorkloadHistory& history, Milliseconds time, ProcessKey key) {
    const auto* frame = history.at(time);
    if (frame)
        for (const auto& sample : frame->samples)
            if (history.metadata(sample.subject).process == key)
                return &sample;
    return nullptr;
}
} // namespace

int main() {
    AttributionCapture capture(10000000, 4, ProcessGrouping::explicitBoundaries);
    std::array<ProcessObservation, 3> tasks;
    for (unsigned i = 0; i < tasks.size(); ++i) {
        auto& task = tasks[i];
        task.key = {4 + 4 * i, 100000000000000000ULL + i};
        task.parent = i ? tasks[i - 1].key.pid : 0;
        task.command = "worker.exe";
        task.executable = "C:/Program Files/Build/worker.exe";
        task.residentBytes = 4096;
        task.laneBoundary = i == 2 ? LaneBoundary::inherited : LaneBoundary::root;
    }
    // POSIX session fields cannot override normalized Windows grouping.
    tasks[2].terminal = 42;
    tasks[2].session = tasks[2].parent;
    AttributionInput input{tasks, {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = 100ms;
    capture.observe(0ms, 0ms, input);
    tasks[1].cpuTicks += 1000000;
    tasks[2].cpuTicks += 2000000;
    capture.observe(100ms, 100ms, input);
    const auto& history = capture.history();
    const auto* parent = processAt(history, 50ms, tasks[1].key);
    const auto* child = processAt(history, 50ms, tasks[2].key);
    if (!parent || !child || parent->cpuCores != 1 || child->cpuCores != 2 || child->residentBytes != 4096 ||
        history.metadata(child->subject).lane != parent->subject || history.frameCount(SubjectKind::cgroup) ||
        history.metadata(child->subject).name() != "worker.exe" || std::isfinite(child->readRate) ||
        std::isfinite(child->writeRate) || history.at(50ms)->coverage.source != WorkloadCounterSource::windows)
        return 1;

    WorkloadHistory saved(4);
    history.publishTo(saved);
    const auto oldKey = tasks[2].key;
    const auto oldRef = history.metadata(child->subject).ref;
    ++tasks[2].key.started;
    tasks[2].cpuTicks = 0;
    capture.observe(200ms, 200ms, input);
    const auto* reused = processAt(history, 150ms, tasks[2].key);
    if (!reused || std::isfinite(reused->cpuCores) || history.metadata(reused->subject).ref == oldRef ||
        !saved.contains(oldRef) || !processAt(saved, 50ms, oldKey))
        return 1;
    tasks[2].cpuTicks += 500000;
    input.coverage.missedProcesses = 1;
    capture.observe(300ms, 300ms, input);
    const auto* latest = processAt(history, 250ms, tasks[2].key);
    if (!latest || latest->cpuCores != .5 || history.at(250ms)->coverage.missedProcesses != 1)
        return 1;

    capture.observe(400ms, 300ms, input);
    if (history.at(350ms))
        return 1;
    input.processes = {};
    for (auto time : {500ms, 600ms, 700ms, 800ms})
        capture.observe(time, time - 100ms, input);
    if (history.contains(oldRef) || !saved.contains(oldRef) || !processAt(saved, 50ms, oldKey))
        return 1;
}
