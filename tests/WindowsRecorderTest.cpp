#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/Recorder.hpp"

#include <cmath>
#include <cstdio>

namespace {
using namespace procglass;
using namespace std::chrono_literals;
bool findSelf(const WorkloadHistory& work, const WorkFrame& frame) {
    for (const auto& sample : frame.samples)
        if (work.metadata(sample.subject).process.pid == GetCurrentProcessId())
            return std::isfinite(sample.cpuCores) && sample.residentBytes > 0;
    return false;
}
} // namespace

int main() {
    auto starting = windows::Recorder::start(true);
    if (!starting) {
        std::fputs(starting.error().c_str(), stderr);
        return 1;
    }
    auto& recorder = **starting;
    const auto status = recorder.workloadCaptureStatus();
    if (status.mode != WorkloadCaptureMode::windows || status.processIntervalMs != 500)
        return 1;

    CpuSnapshot held;
    WorkloadHistory heldWork;
    bool ready = false;
    const auto deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(recorder.notification(), 1000) != WAIT_OBJECT_0 ||
            !recorder.readLatest(held, true, &heldWork))
            return 1;
        if (heldWork.frameCount() > 2 && held.end > 150ms) {
            const auto& frame = heldWork.frame(heldWork.frameCount() - 1);
            if (frame.coverage.processScan && frame.coverage.source == WorkloadCounterSource::windows &&
                findSelf(heldWork, frame) && held.history.summarize(0ms, held.end).covered > 0ms) {
                ready = true;
                break;
            }
        }
    }
    if (!ready || heldWork.frameCapacity(SubjectKind::process) != windows::Recorder::processFrames ||
        heldWork.frameCount(SubjectKind::cgroup))
        return 1;

    const auto oldEnd = held.end;
    const auto captureAt = heldWork.frame(heldWork.frameCount() - 1).end - 1ms;
    const auto oldId = heldWork.publicationId();
    if (held.hardware.at(oldEnd - 1ms) == nullptr)
        return 1;
    recorder.setSamplingInterval(SamplingInterval{2});
    Sleep(720);
    CpuSnapshot latest;
    WorkloadHistory latestWork;
    if (WaitForSingleObject(recorder.notification(), 0) != WAIT_OBJECT_0 ||
        !recorder.readLatest(latest, true, &latestWork) || latest.end <= oldEnd + 200ms ||
        latestWork.publicationId() == oldId || held.end != oldEnd || heldWork.publicationId() != oldId)
        return 1;
    const auto* oldWork = heldWork.at(captureAt);
    if (!oldWork || !findSelf(heldWork, *oldWork))
        return 1;

    // Controls interrupt a long timer. Joining while it is armed should never wait for the full cadence.
    recorder.setSamplingInterval(SamplingInterval{SamplingInterval::lastStep});
    const auto stop = GetTickCount64();
    starting->reset();
    if (GetTickCount64() - stop >= 5000)
        return 1;
}
