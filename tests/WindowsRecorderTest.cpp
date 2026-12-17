#include "collect/CaptureSchedule.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NetworkScan.hpp"
#include "collect/windows/ProcessSnapshot.hpp"
#include "collect/windows/Recorder.hpp"

#include <cmath>
#include <cstdio>
#include <string_view>

namespace {
using namespace procglass;
using namespace std::chrono_literals;
bool findSelf(const WorkloadHistory& work, const WorkFrame& frame) {
    for (const auto& sample : frame.samples)
        if (const auto& meta = work.metadata(sample.subject); meta.process.pid == GetCurrentProcessId())
            return std::isfinite(sample.cpuCores) && sample.residentBytes > 0 && !meta.executable.empty() &&
                   meta.invocationObserved && meta.executable.find('\\') == std::string::npos;
    return false;
}
auto networkTail(const WorkloadHistory& work) {
    const auto parts = work.network().intervals();
    return parts[1].empty() ? parts[0] : parts[1];
}

bool checkScheduling(bool fast) {
    const auto period = windows::Recorder::processPeriod(fast);
    CaptureSchedule schedule(true, period, std::nullopt);
    const auto first = schedule.takeDue(0ms);
    schedule.setInterval(SamplingInterval{SamplingInterval::lastStep}, 0ms);
    const auto late = schedule.takeDue(4 * period + 20ms);
    if (!first.hardware || !first.workloads || late.hardware || late.workloads != 4 * period ||
        schedule.nextDeadline() != 5 * period || schedule.takeDue(4 * period + 21ms).workloads)
        return false;
    const auto capacity = windows::Recorder::processFrames(fast);
    AttributionCapture capture(10000000, capacity, ProcessGrouping::explicitBoundaries);
    ProcessObservation task;
    task.key = {17, 1};
    task.laneBoundary = LaneBoundary::root;
    AttributionInput input{std::span(&task, 1), {.processScan = true, .source = WorkloadCounterSource::windows}};
    input.period = period;
    const auto& work = capture.history();
    capture.observe(0ms, 0ms, input);
    capture.observe(3 * period, 3 * period, input); // missed two deadlines
    capture.observe(4 * period, 3 * period, input); // suspend
    input.coverage.source = WorkloadCounterSource::procfs;
    capture.observe(5 * period, 4 * period, input);
    input.coverage.source = WorkloadCounterSource::windows;
    capture.observe(6 * period, 5 * period, input);
    if (work.at(period) || work.at(3 * period) || work.at(4 * period) || work.at(5 * period))
        return false;
    // Churn beyond both the five-minute retention time and the identity catalog size.
    constexpr unsigned end = WorkloadHistory::catalogLimit + 20;
    for (unsigned i = 7; i <= end; ++i) {
        task.key.started = i;
        capture.observe(i * period, (i - 1) * period, input);
    }
    return networkTail(work).empty() && work.frameCount() == capacity - 1 && work.slots() <= capacity &&
           work.frame(0).begin == end * period - WorkloadHistory::retention && work.retiredSubjects() > 0 &&
           !std::isfinite(work.frame(work.frameCount() - 1).samples.front().cpuCores);
}
bool changeCadence() {
    CaptureSchedule schedule(true, 500ms, std::nullopt);
    const auto first = schedule.takeDue(0ms);
    schedule.setWorkloadPeriod(100ms, 320ms);
    const auto before = schedule.takeDue(320ms);
    const auto shared = schedule.takeDue(400ms);
    schedule.setWorkloadPeriod(500ms, 400ms);
    const auto normal = schedule.takeDue(500ms);
    schedule.setWorkloadPeriod(100ms, 500ms);
    if (first.hardware != 0ms || first.workloads != 0ms || before.hardware != 300ms || before.workloads ||
        shared.hardware != 400ms || shared.workloads != 400ms || normal.hardware != 500ms ||
        normal.workloads != 500ms || schedule.takeDue(500ms).workloads || schedule.nextDeadline() != 600ms)
        return false;
    const auto late = schedule.takeDue(966ms);
    return late.hardware == 900ms && late.workloads == 900ms && schedule.nextDeadline() == 1s;
}

bool switched(windows::Recorder& recorder, bool fast, CpuSnapshot& snapshot, WorkloadHistory& work) {
    const auto period = windows::Recorder::processPeriod(fast);
    const auto before = recorder.statistics().scans;
    recorder.setFastWorkloads(fast);
    const auto deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(recorder.notification(), 1500) != WAIT_OBJECT_0 ||
            !recorder.readLatest(snapshot, true, &work))
            return false;
        if (recorder.statistics().scans < before + 4 || work.frameCount() < 3)
            continue;
        const auto& last = work.frame(work.frameCount() - 1);
        const auto elapsed = last.end - work.frame(work.frameCount() - 3).end;
        if (elapsed > period && elapsed < 3 * period && findSelf(work, last))
            return recorder.workloadCaptureStatus().processIntervalMs == period.count() &&
                   work.frameCapacity() == windows::Recorder::processFrames(true);
    }
    return false;
}

bool checkNetwork(const CpuSnapshot& snapshot, const WorkloadHistory& work, bool supported, bool requireInterface) {
    const auto tail = networkTail(work);
    const auto* hardware = snapshot.hardware.at(snapshot.end - 1ms);
    if (!hardware)
        return false;
    const auto rx = hardware->measured[Metric::receive];
    const auto tx = hardware->measured[Metric::transmit];
    std::printf("end_ms=%lld process_network=%s rx=%g tx=%g\n", static_cast<long long>(snapshot.end.count()),
                tail.empty() ? "absent" : "recorded", rx, tx);
    if (requireInterface && (!std::isfinite(rx) || !std::isfinite(tx) || rx < 0 || tx < 0))
        return false;
    if (!supported)
        return tail.empty();
    return !tail.empty() && tail.back().measured && tail.back().begin < tail.back().end;
}

int checkCadence(bool fast, bool supported, bool requireInterface) {
    auto starting = windows::Recorder::start(true, {}, {}, fast);
    if (!starting) {
        std::fputs(starting.error().c_str(), stderr);
        return 1;
    }
    auto& recorder = **starting;
    const auto status = recorder.workloadCaptureStatus();
    if (status.mode != WorkloadCaptureMode::windows || status.processIntervalMs != (fast ? 100 : 500))
        return 1;

    windows::RecorderDeadlines due;
    CpuSnapshot held;
    WorkloadHistory heldWork;
    bool ready = false;
    const auto deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(recorder.notification(), 1000) != WAIT_OBJECT_0 ||
            !recorder.readLatest(held, true, &heldWork, false, &due))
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
    if (!ready || heldWork.frameCapacity(SubjectKind::process) != windows::Recorder::processFrames(fast) ||
        heldWork.frameCount(SubjectKind::cgroup))
        return 1;

    if (due.hardware <= 0ms || due.processes <= 0ms || due.hardware % 100ms != 0ms ||
        due.processes % windows::Recorder::processPeriod(fast) != 0ms)
        return 1;
    const auto oldEnd = held.end;
    const auto captureAt = heldWork.frame(heldWork.frameCount() - 1).end - 1ms;
    const auto oldId = heldWork.publicationId();
    const auto oldNetwork = networkTail(heldWork);
    std::printf("period_ms=%d\n", fast ? 100 : 500);
    if (!checkNetwork(held, heldWork, supported, requireInterface))
        return 1;
    recorder.setSamplingInterval(SamplingInterval{2});
    Sleep(720);
    // A tray observer can copy one endpoint and its deadline without
    // acknowledging the event or borrowing storage after the callback.
    windows::RecorderDeadlines inspected, published;
    Milliseconds observed{-1};
    recorder.inspectWorkloads(
        &observed,
        [](void* data, const WorkloadHistory& history) {
            if (history.frameCount())
                *static_cast<Milliseconds*>(data) = history.frame(history.frameCount() - 1).end;
        },
        &inspected);
    if (inspected.processes <= due.processes || inspected.processes % windows::Recorder::processPeriod(fast) != 0ms ||
        observed < inspected.processes)
        return 1;
    CpuSnapshot latest;
    WorkloadHistory latestWork;
    if (WaitForSingleObject(recorder.notification(), 0) != WAIT_OBJECT_0 ||
        !recorder.readLatest(latest, true, &latestWork, false, &published) || latest.end <= oldEnd + 200ms ||
        published.processes < inspected.processes || !latestWork.frameCount() ||
        (published.processes == inspected.processes && latestWork.frame(latestWork.frameCount() - 1).end != observed) ||
        latestWork.publicationId() == oldId || held.end != oldEnd || heldWork.publicationId() != oldId)
        return 1;
    const auto stats = recorder.statistics();
    if (stats.scans < latestWork.frameCount() || !stats.timerWakes || !stats.discovered || !stats.snapshots ||
        recorder.workloadCaptureStatus().processIntervalMs != status.processIntervalMs)
        return 1;
    if (!stats.pathBatches || stats.pathBatches > stats.scans || stats.gpuBatches > stats.scans ||
        stats.gpuOverruns > stats.gpuBatches || (recorder.devices().gpus.empty() && stats.gpuBatches))
        return 1;
    const auto* oldWork = heldWork.at(captureAt);
    if (!checkNetwork(latest, latestWork, supported, requireInterface))
        return 1;
    if (!oldNetwork.empty() && (heldWork.network().at(oldNetwork.back().begin) != &oldNetwork.back() ||
                                networkTail(latestWork).back().end <= oldNetwork.back().end))
        return 1;
    if (!oldWork || !findSelf(heldWork, *oldWork))
        return 1;

    // Controls interrupt a long timer. Joining while it is armed should never wait for the full cadence.
    recorder.setSamplingInterval(SamplingInterval{SamplingInterval::lastStep});
    if (!fast && (!switched(recorder, true, latest, latestWork) || !switched(recorder, false, latest, latestWork) ||
                  !latestWork.at(captureAt) || latestWork.at(captureAt)->id != oldWork->id ||
                  heldWork.publicationId() != oldId || !findSelf(heldWork, *oldWork)))
        return 1;
    const auto stop = GetTickCount64();
    starting->reset();
    return GetTickCount64() - stop >= 5000;
}
#ifdef PROCGLASS_WINDOWS_NVIDIA
int checkProfiler(bool expectActive, bool full) {
    auto owner = windows::Recorder::start(true, {}, {}, true);
    if (!owner || (*owner)->devices().gpus.size() != 1)
        return 2;
    auto& recorder = **owner;
    CpuSnapshot held, latest;
    WorkloadHistory work{windows::Recorder::processFrames(true)};
    if (!recorder.readLatest(latest) || latest.hardware.usingGpuCounters(0))
        return 1;
    // A missing adapter must never substitute the only installed GPU.
    recorder.setGraphLayout(GraphLayout{std::vector<GraphSpec>{{Resource::gpu, "missing-adapter"}}});
    // The automatic request must expire with this selection. Selecting a
    // real adapter later may only retry ordinary access.
    recorder.setNvidiaCounters(true, true);
    Sleep(500);
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (recorder.requestNvidiaElevation() || recorder.workloadCaptureStatus().nvidiaHelper)
        return 1;
#endif
    if (recorder.statistics().nvidiaAttempts || recorder.statistics().nvidiaActive ||
        recorder.workloadCaptureStatus().nvidiaIssue != windows::NvidiaIssue::selectAdapter)
        return 1;
    recorder.setGraphLayout({});
    const auto runs = expectActive ? 2 : 1;
    for (int pass = 0; pass < runs; ++pass) {
        if (pass)
            recorder.setNvidiaCounters(true);
        const auto start = recorder.elapsed();
        const auto duration = full && pass == 0 ? 310s : 4s;
        bool active{}, lost{};
        Milliseconds last{};
        unsigned changes{}, gaps{};
        do {
            if (WaitForSingleObject(recorder.notification(), 2000) != WAIT_OBJECT_0 ||
                !recorder.readLatest(latest, true, &work))
                return 1;
            const auto& hardware = latest.hardware;
            if (hardware.usingGpuCounters(0)) {
                if (!active && !recorder.readLatest(held, false, nullptr, true))
                    return 1;
                active = true;
                hardware.forMetric(Metric::gpuExecution, 0, [&](const auto& ring) {
                    const auto parts = ring.intervals();
                    const auto tail = parts[1].empty() ? parts[0] : parts[1];
                    if (!tail.empty() && tail.back().end > last) {
                        const auto& sample = tail.back();
                        if (last.count() && sample.begin != last)
                            ++gaps;
                        last = sample.end;
                        ++changes;
                    }
                });
            } else if (active)
                lost = true;
        } while (recorder.elapsed() - start < duration);
        const auto readings = [&](const HardwareHistory& history) {
            unsigned count{};
            history.forMetric(Metric::gpuExecution, 0, [&](const auto& ring) {
                for (auto part : ring.intervals())
                    for (const auto& row : part) {
                        const auto exec = history.valueAt(Metric::gpuExecution, row.begin, 0);
                        const auto bw = history.valueAt(Metric::gpuBandwidth, row.begin, 0);
                        if (exec >= 0 && exec <= 1 && bw >= 0 && bw <= 1)
                            ++count;
                    }
            });
            return count;
        };
        const auto retained = readings(latest.hardware);
        std::printf("pass=%d active=%d lost=%d changes=%u reader_skips=%u retained=%u held=%u scans=%llu\n", pass,
                    active, lost, changes, gaps, retained, readings(held.hardware), recorder.statistics().scans);
        std::fflush(stdout);
        const auto issue = recorder.workloadCaptureStatus().nvidiaIssue;
        if ((issue == windows::NvidiaIssue::none) != expectActive || issue == windows::NvidiaIssue::selectAdapter ||
            recorder.statistics().nvidiaAttempts != static_cast<unsigned>(pass + 1) || !work.frameCount() ||
            !latest.end.count() || active != expectActive || lost ||
            (active && (retained < (duration > 4s ? 3000u : 12u) || !readings(held.hardware))))
            return 1;
        recorder.setNvidiaCounters(false);
#ifdef PROCGLASS_WINDOWS_SAMPLER
        if (recorder.requestNvidiaElevation() || recorder.workloadCaptureStatus().nvidiaHelper)
            return 1;
#endif
        if (recorder.workloadCaptureStatus().nvidiaIssue != windows::NvidiaIssue::none ||
            !recorder.readLatest(latest) || latest.hardware.usingGpuCounters(0) ||
            (active && (!retained || !held.hardware.usingGpuCounters(0) || !readings(latest.hardware))))
            return 1;
        Sleep(500);
        if (!recorder.readLatest(latest) || latest.hardware.usingGpuCounters(0))
            return 1;
    }
    return 0;
}
#endif
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
#ifdef PROCGLASS_WINDOWS_NVIDIA
    if (argc == 2 &&
        (mode == "--require-nvidia" || mode == "--require-nvidia-fallback" || mode == "--nvidia-five-minutes"))
        return checkProfiler(mode != "--require-nvidia-fallback", mode == "--nvidia-five-minutes");
#endif
    const bool legacy = mode == "--require-legacy-network";
    if (argc > 2 || (argc == 2 && !legacy && mode != "--require-interface"))
        return 2;
    const auto build = windows::detail::systemBuild();
    const bool supported = windows::detail::readNetworkCounters(GetCurrentProcess()).has_value();
    std::printf("build=%u process_network=%s\n", build, supported ? "available" : "unavailable");
    if (legacy && (!build || build >= 26100 || supported)) {
        std::fputs("Legacy checks require a known build below 26100 without process network counters.\n", stderr);
        return 2;
    }
    const bool requireInterface = legacy || mode == "--require-interface";
    return !changeCadence() || !checkScheduling(false) || !checkScheduling(true) ||
           checkCadence(false, supported, requireInterface) || checkCadence(true, supported, requireInterface);
}
