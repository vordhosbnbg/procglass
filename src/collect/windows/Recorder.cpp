#include "collect/windows/Recorder.hpp"
#include "collect/BackgroundReads.hpp"
#include "collect/CaptureSchedule.hpp"
#include "collect/windows/CaptureClock.hpp"
#include "collect/windows/ClientPoller.hpp"
#include "collect/windows/CpuSampler.hpp"
#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/IoSampler.hpp"
#include "collect/windows/NativeHandle.hpp"
#include "collect/windows/NetworkScan.hpp"
#include "collect/windows/ProcessScan.hpp"
#include "collect/windows/WddmClients.hpp"

#ifdef PROCGLASS_WINDOWS_NVIDIA
#include "collect/windows/NvidiaSession.hpp"
#ifdef PROCGLASS_WINDOWS_SAMPLER
#include "collect/windows/NvidiaSampler.hpp"
#include "collect/windows/NvidiaTask.hpp"
#endif
#include <condition_variable>
#include <powrprof.h>
#include <type_traits>
#endif
#include <atomic>
#include <mutex>
#include <system_error>
#include <thread>

namespace procglass::windows {
using namespace std::chrono_literals;
namespace {
ClockReading midpoint(ClockReading begin, ClockReading end) {
    return {begin.boot + (end.boot - begin.boot) / 2, begin.awake + (end.awake - begin.awake) / 2};
}
class ProcessPaths {
    struct Request {
        ProcessKey key;
        std::optional<CaptureClock> clock;
    };
    using Reads = BackgroundReads<Request, ProcessObservation, 128>;
    Reads reads_{[](Request request, ProcessObservation& result) {
        detail::readProcessPath(request.key, result);
        if (!result.executable.empty())
            result.invocationObserved = request.clock->now().boot;
    }};
    std::array<ProcessObservation, Reads::batchLimit> results_;
    std::array<const ProcessObservation*, Reads::batchLimit> resolved_;
    std::array<Request, ProcessScan::limit> pending_;
    unsigned queued_{};
    std::uint64_t batches_{};

  public:
    [[nodiscard]] std::uint64_t batches() const {
        return batches_;
    }
    std::span<const ProcessObservation* const> update(const CaptureClock& clock, std::span<const ProcessKey> keys) {
        const auto count = reads_.receive(results_);
        unsigned ready{};
        for (const auto& result : std::span(results_).first(count))
            if (result.invocationObserved)
                resolved_[ready++] = &result;
        // Prefer short-lived new workers over the startup backlog. At capacity the
        // snapshot's own basename still identifies each omitted path.
        for (const auto key : keys) {
            if (queued_ == pending_.size())
                break;
            pending_[queued_++] = {key, clock};
        }
        const auto batch = std::min(queued_, Reads::batchLimit);
        if (batch && reads_.submit(std::span(pending_).first(queued_).last(batch))) {
            queued_ -= batch;
            ++batches_;
        }
        return std::span(resolved_).first(ready);
    }
};
struct Workloads {
    ProcessScan scan{ProcessReader::snapshot};
    NetworkScan network;
    ProcessPaths paths;
    AttributionCapture capture;
    WddmClients clients;
    std::unique_ptr<detail::ClientPoller<>> poller;
    Milliseconds previousPeriod;
    Workloads(bool fast, const GpuSampler& gpu, const CaptureClock& clock)
        : capture(CpuSampler::ticksPerSecond, Recorder::processFrames(fast), ProcessGrouping::explicitBoundaries),
          clients(gpu), previousPeriod(Recorder::processPeriod(fast)) {
        if (std::ranges::any_of(clients.adapters(), [](auto luid) { return luid != 0; })) {
            capture.reserveClientValues();
            poller = std::make_unique<detail::ClientPoller<>>(clients, clock);
        }
    }
};
} // namespace

struct Recorder::State {
    detail::NativeHandle control, timer, ready;
    std::atomic<int> step;
    std::mutex mutex;
    DeviceNames catalog;
    IoSampler io{catalog};
    GpuSampler gpu{catalog.gpus};
    CpuSampler cpu;
    detail::NativeHandle lowMemory{detail::ownHandle(CreateMemoryResourceNotification(LowMemoryResourceNotification))};
    CpuCapture capture{catalog, CpuSampler::ticksPerSecond};
    CaptureClock clock;
    Milliseconds nextTemperature{}, nextReady{};
    TrackingSources requested;
    std::optional<TrackingSources> inFlight;
    unsigned primaryDisk{missingDevice}, primaryInterface{missingDevice};
    std::unique_ptr<Workloads> work;
    std::atomic<bool> fastWorkloads;
    RecorderStatistics stats;
    RecorderDeadlines deadlines;
    ProcessObserver observer{};
    std::uint64_t timerWakes{}, gpuGeneration{};
    bool failed{};
    std::thread worker;
#ifdef PROCGLASS_WINDOWS_NVIDIA
    // Session creation and teardown can block in the driver. Only the
    // completed interval copy shares the recorder's publication lock.
    std::condition_variable profileChanged;
    std::thread profiler;
    std::filesystem::path profileCache;
    std::atomic<NvidiaIssue> nvidiaIssue{};
#ifdef PROCGLASS_WINDOWS_SAMPLER
    enum class Access { ordinary, askOnDenial, helper, scheduled };
    std::atomic<Access> access{};
    std::atomic<NvidiaTask> task{};
    std::atomic<NvidiaTaskResult> taskResult{};
    NvidiaTaskAction taskAction{};
#endif
    bool profileRequested{}, sessionRunning{}, suspended{}, settling{};
    std::uint64_t revision{};
    std::optional<ClockReading> lastProfileCheck;
    void changeProfile(bool afterWake = false) {
        settling = afterWake;
#ifdef PROCGLASS_WINDOWS_SAMPLER
        // A graph change, suspend or ordinary retry never repeats a UAC prompt.
        access = Access::ordinary;
#endif
        nvidiaIssue =
            profileRequested && requested.gpuBusy.count() != 1 ? NvidiaIssue::selectAdapter : NvidiaIssue::none;
        ++revision;
        capture.observeGpuCounters(GpuPercentages::capacity, {});
        SetEvent(ready.get());
        profileChanged.notify_all();
    }
#ifdef PROCGLASS_WINDOWS_SAMPLER
    void startHelper(Access mode = Access::helper) {
        changeProfile();
        access = mode;
    }
#endif
    bool startProfiler() {
        if (profiler.joinable())
            return true;
        try {
            profiler = std::thread(&State::profile, this);
            return true;
        } catch (const std::system_error&) {
            nvidiaIssue = NvidiaIssue::startupFailed;
            SetEvent(ready.get());
            return false;
        }
    }
    static ULONG CALLBACK power(void* context, ULONG event, void*) {
        auto& self = *static_cast<State*>(context);
        std::unique_lock lock(self.mutex);
        if (event == PBT_APMSUSPEND) {
            ++self.stats.nvidiaSuspends;
            self.suspended = true;
            self.changeProfile();
            // The profiler thread owns all driver calls. Give it a bounded
            // chance to release the device before Windows stops the driver.
            self.profileChanged.wait_for(lock, 500ms, [&] { return !self.sessionRunning; });
        } else if (event == PBT_APMRESUMEAUTOMATIC) {
            ++self.stats.nvidiaResumes;
            self.suspended = false;
            self.lastProfileCheck.reset();
            self.changeProfile(true);
        }
        return ERROR_SUCCESS;
    }
    void profile() {
#ifndef DEVICE_NOTIFY_CALLBACK
        // LLVM-MinGW declares the registration function but omits the callback payload.
        constexpr DWORD DEVICE_NOTIFY_CALLBACK = 2;
        struct DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS {
            decltype(&power) callback;
            void* context;
        };
#endif
        DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS subscription{power, this};
        HPOWERNOTIFY handle{};
        // Unregister after dropping the publication lock. Clock discontinuity
        // detection remains available if registration fails.
        const auto status = PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, &subscription, &handle);
        const std::unique_ptr<std::remove_pointer_t<HPOWERNOTIFY>, decltype(&PowerUnregisterSuspendResumeNotification)>
            registration(status == ERROR_SUCCESS ? handle : nullptr, PowerUnregisterSuspendResumeNotification);
        std::uint64_t seen{};
        std::unique_lock lock(mutex);
        for (;;) {
            const auto cancelled = [&] { return seen != revision || !step.load(); };
            profileChanged.wait(lock, cancelled);
            if (!step.load())
                return;
            seen = revision;
#ifdef PROCGLASS_WINDOWS_SAMPLER
            const auto action = std::exchange(taskAction, NvidiaTaskAction::none);
            if (action != NvidiaTaskAction::none) {
                lock.unlock();
                try {
                    taskResult = detail::task::configure(action);
                    task = detail::task::inspect();
                } catch (const std::bad_alloc&) {
                    taskResult = NvidiaTaskResult::failed;
                    task = NvidiaTask::invalid;
                }
                lock.lock();
                SetEvent(ready.get());
                if (cancelled())
                    continue;
            }
#endif
            if (suspended || !profileRequested || requested.gpuBusy.count() != 1)
                continue;
            // Allow the display driver to resume. A settings change or
            // shutdown cancels both waits without waiting for the driver.
            if (settling && profileChanged.wait_for(lock, 1s, cancelled))
                continue;
            const auto start = clock.now().awake;
            auto issue = NvidiaIssue::adapterUnavailable;
            ++stats.nvidiaAttempts;
            sessionRunning = true;
            std::size_t slot{};
            while (!requested.gpuBusy.test(slot))
                ++slot;
            const auto* clients = work ? &work->clients : nullptr;
#ifdef PROCGLASS_WINDOWS_SAMPLER
            const auto request = access.load();
#endif
            lock.unlock();
            try {
                const auto ids = clients ? clients->adapters() : WddmClients(gpu).adapters();
                const auto luid = ids[slot];
                if (luid && slot < catalog.gpus.size() && std::ranges::count(ids, luid) == 1) {
                    const auto publish = [&](std::span<const GpuCounterInterval> rows) {
                        std::lock_guard guard(mutex);
                        if (seen != revision || !step.load())
                            return false;
                        if (!rows.empty()) {
                            capture.observeGpuCounters(slot, rows);
                            SetEvent(ready.get());
                        }
                        return true;
                    };
                    const detail::PmAdapter adapter{luid, catalog.gpus[slot].id};
#ifdef PROCGLASS_WINDOWS_SAMPLER
                    if (request == Access::scheduled)
                        issue = detail::sampler::receiveScheduled(clock, adapter, publish);
                    else if (request == Access::helper)
                        issue = detail::sampler::receive(clock, adapter, publish);
                    else
#endif
                        issue = detail::runNvidiaSession(clock, adapter, profileCache, publish);
                }
            } catch (const std::bad_alloc&) {
                issue = NvidiaIssue::startupFailed;
            }
            lock.lock();
            sessionRunning = false;
            profileChanged.notify_all();
            if (cancelled())
                continue;
#ifdef PROCGLASS_WINDOWS_SAMPLER
            // Only the original request can consume the startup opt-in. The
            // helper gets its own revision and cannot trigger another prompt.
            if ((request == Access::ordinary || request == Access::askOnDenial) && issue == NvidiaIssue::accessDenied) {
                if (task == NvidiaTask::ready) {
                    startHelper(Access::scheduled);
                    continue;
                }
                if (request == Access::askOnDenial && task != NvidiaTask::invalid) {
                    startHelper();
                    continue;
                }
            }
            access = Access::ordinary;
#endif
            nvidiaIssue = issue;
            capture.observeGpuCounters(GpuPercentages::capacity, {});
            SetEvent(ready.get());
            // A session can start after S3 and then deliver invalid timestamps.
            // Keep the gap and try a fresh anchor once after 15 seconds.
            // Never repeat a denied or unavailable startup.
            const auto remaining = start + 15s - clock.now().awake;
            if (settling && issue == NvidiaIssue::interrupted && remaining > 0ms &&
                !profileChanged.wait_for(lock, remaining, cancelled))
                changeProfile();
        }
    }
#endif

    State(bool workloads, const GraphLayout& layout, SamplingInterval interval, bool fast)
        : step(interval.step()), requested(resolveGraphs(layout, catalog).tracking), fastWorkloads(fast) {
        const auto defaults = resolveGraphs({}, catalog);
        for (const auto& row : std::span(defaults.rows).first(defaults.count)) {
            if (row.resource == Resource::disk)
                primaryDisk = row.slot;
            if (row.resource == Resource::network)
                primaryInterface = row.slot;
        }
        if (workloads)
            work = std::make_unique<Workloads>(fast, gpu, clock);
    }

    bool waitUntil(Milliseconds deadline) {
        // Relative deadlines leave the timer asleep during suspend. The clock still records the elapsed gap.
        const auto delay = std::max(deadline - clock.now().boot, 0ms);
        if (delay == 0ms)
            return true;
        LARGE_INTEGER relative{};
        relative.QuadPart = -delay.count() * 10000;
        if (!SetWaitableTimer(timer.get(), &relative, 0, nullptr, nullptr, FALSE))
            return false;
        const HANDLE events[]{control.get(), timer.get()};
        const auto result = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, INFINITE);
        timerWakes += result == WAIT_OBJECT_0 + 1;
        return result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1;
    }
    void sampleHardware(SamplingInterval interval, LogicalCpuCounters& logical, Milliseconds due) {
        TrackingSources sources;
        std::uint64_t generation{};
        {
            std::lock_guard lock(mutex);
            sources = requested;
            generation = gpuGeneration;
            inFlight = sources;
        }
        const auto before = clock.now();
        CpuCounters aggregate{};
        logical.clear();
        const bool observedCpu = cpu.read(aggregate, sources.cpuDetails ? &logical : nullptr);
        HardwareReading hardware;
        const bool readyDue = sources.cpuDetails && due >= nextReady;
        std::optional<unsigned> readyThreads;
        if (readyDue) {
            readyThreads = cpu.readyThreads();
            nextReady = due + 500ms;
        }
        if (sources.ram) {
            hardware.memory = readMemory();
            BOOL low{};
            if (lowMemory && QueryMemoryResourceNotification(lowMemory.get(), &low))
                hardware.lowMemory = low != FALSE;
        }
        io.read(sources, hardware.disks, hardware.interfaces);
        gpu.read(sources, clock, generation, hardware.vram, interval.duration());
        const bool thermalsDue = sources.gpuBusy.any() && due >= nextTemperature;
        Temperatures readings;
        if (thermalsDue) {
            readings = gpu.temperatures(sources);
            nextTemperature = due + 1s;
        }
        if (primaryDisk < hardware.disks.size())
            hardware.disk = hardware.disks[primaryDisk];
        if (primaryInterface < hardware.interfaces.size())
            hardware.network = hardware.interfaces[primaryInterface];
        const auto after = clock.now();
        const bool valid = remainedAwake(before, after);
        const auto at = valid ? midpoint(before, after) : after;
        std::lock_guard lock(mutex);
#ifdef PROCGLASS_WINDOWS_NVIDIA
        if (profileRequested && !suspended && lastProfileCheck && !remainedAwake(*lastProfileCheck, after))
            changeProfile(true);
        lastProfileCheck = after;
#endif
        if (!valid)
            hardware = {};
        hardware.retainSources(*inFlight, primaryDisk, primaryInterface);
        if (!inFlight->cpuDetails || !valid)
            logical.clear();
        capture.observe(at.boot, at.awake, observedCpu && valid ? std::optional{aggregate} : std::nullopt, hardware,
                        interval, logical);
        if (valid && generation == gpuGeneration)
            for (std::size_t slot = 0; slot < catalog.gpus.size(); ++slot)
                if (inFlight->gpuBusy[slot])
                    capture.observeBusy(slot, gpu.busy(slot));
        if (readyDue)
            capture.observeReadyThreads(at.boot, at.awake, valid && inFlight->cpuDetails ? readyThreads : std::nullopt,
                                        std::max(interval.duration(), 500ms));
        if (thermalsDue)
            capture.observeTemperatures(at.boot, at.awake, valid ? readings : Temperatures{}, *inFlight,
                                        std::max(interval.duration(), 1000ms), false);
        deadlines.hardware = due;
        inFlight.reset();
        if (work)
            work->capture.advance(at.boot);
    }
    void sampleProcesses(Milliseconds due, Milliseconds period) {
        const auto before = clock.now();
        const bool sampled = work->scan.sample();
        const auto after = clock.now();
        const bool usable = sampled && remainedAwake(before, after);
        const auto at = usable ? midpoint(before, after) : after;
        const auto coverage = work->scan.coverage();
        if (observer)
            observer(coverage);
        AttributionInput input{work->scan.processes(), coverage.work};
        if (usable) {
            input.exits = work->scan.exits();
            input.diskCharges = work->scan.diskCharges();
        }
        // The per-handle query follows the process snapshot. Keep its midpoint
        // independent, including when both reads serve the same deadline.
        const auto networkBegin = clock.now();
        const auto totals =
            work->network.read(usable ? input.processes : std::span<const ProcessObservation>{}, networkBegin.boot);
        const auto networkEnd = clock.now();
        const auto network = work->network.coverage();
        if (usable && network.supported && remainedAwake(after, networkEnd)) {
            const auto time = midpoint(networkBegin, networkEnd);
            input.network = NetworkObservation{time.boot,      time.awake,      totals,
                                               network.denied, network.missing, work->network.exits()};
        }
        input.resolvedInvocations = work->paths.update(clock, work->scan.discoveries());
        // A transition from 500 to 100 ms can finish a legitimate slower
        // interval. Use its actual elapsed time with the prior lateness bound.
        input.period = std::max(period, work->previousPeriod);
        input.coverage.processScan = usable;
        if (!usable)
            input.processes = {};
        std::lock_guard lock(mutex);
        deadlines.processes = due;
        ++stats.scans;
        stats.snapshots += coverage.snapshot;
        stats.discovered += coverage.discovered;
        stats.accessDenied += coverage.accessDenied;
        stats.missed += input.coverage.missedProcesses;
        const auto elapsed = (after.boot - before.boot).count();
        ++stats.scanMilliseconds[std::clamp<std::int64_t>(elapsed, 0, stats.scanMilliseconds.size() - 1)];
        // A single short burst above 256 live rows used to double all 3,001 frames.
        const auto rows = input.processes.size() + input.exits.size();
        if (rows)
            work->capture.reserveProcessSamples((rows + 63) / 64 * 64);
        work->capture.observe(at.boot, at.awake, input);
        stats.pathBatches = work->paths.batches();
        if (work->poller) {
            work->poller->sample(work->capture, at, usable, due, period, requested, gpuGeneration, input.processes);
            stats.gpuBatches = work->poller->requests();
            stats.gpuOverruns = work->poller->overruns();
        }
        work->previousPeriod = period;
    }
    void collect() {
        auto fast = work && work->previousPeriod == processPeriod(true);
        CaptureSchedule schedule{bool(work), processPeriod(fast), std::nullopt};
        LogicalCpuCounters logical;
        for (;;) {
            const auto requestedStep = step.load();
            if (requestedStep == 0)
                return;
            const SamplingInterval interval{requestedStep};
            const auto requestedFast = fastWorkloads.load();
            if (work && fast != requestedFast) {
                fast = requestedFast;
                if (fast) {
                    std::lock_guard lock(mutex);
                    work->capture.ensureProcessFrames(processFrames(fast));
                }
            }
            const auto now = clock.now();
            schedule.setWorkloadPeriod(processPeriod(fast), now.boot);
            schedule.setInterval(interval, now.boot);
            const auto due = schedule.takeDue(now.boot);
            if (due.hardware)
                sampleHardware(interval, logical, *due.hardware);
            if (due.workloads)
                sampleProcesses(*due.workloads, processPeriod(fast));
            if (due.hardware || due.workloads) {
                std::lock_guard lock(mutex);
                stats.timerWakes = timerWakes;
                SetEvent(ready.get());
            }
            if (!waitUntil(schedule.nextDeadline()))
                break;
        }
        std::lock_guard lock(mutex);
        failed = true;
        SetEvent(ready.get());
    }
};

Recorder::Recorder(bool workloads, const GraphLayout& layout, SamplingInterval interval, bool fast)
    : state_(std::make_unique<State>(workloads, layout, interval, fast)) {}
std::expected<std::unique_ptr<Recorder>, std::string>
Recorder::start(bool workloads, const GraphLayout& layout, SamplingInterval interval, bool fast,
                ProcessObserver observer, [[maybe_unused]] std::filesystem::path profileCache) {
    try {
        auto recorder = std::unique_ptr<Recorder>(new Recorder(workloads, layout, interval, fast));
        auto& state = *recorder->state_;
        state.observer = observer;
#ifdef PROCGLASS_WINDOWS_NVIDIA
        state.profileCache = std::move(profileCache);
#endif
        state.control = detail::ownHandle(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        state.ready = detail::ownHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        state.timer = detail::ownHandle(CreateWaitableTimerW(nullptr, FALSE, nullptr));
        if (!state.control || !state.ready || !state.timer)
            return std::unexpected("Cannot create Windows recorder events or waitable timer");
        state.worker = std::thread(&State::collect, &state);
        return recorder;
    } catch (const std::system_error& error) {
        return std::unexpected(std::string(error.what()));
    }
}
Recorder::~Recorder() {
    if (state_->worker.joinable()) {
        state_->step.store(0);
        SetEvent(state_->control.get());
#ifdef PROCGLASS_WINDOWS_NVIDIA
        if (state_->profiler.joinable()) {
            {
                std::lock_guard lock(state_->mutex);
                state_->profileChanged.notify_all();
            }
            state_->profiler.join();
        }
#endif
        state_->worker.join();
    }
}
const DeviceNames& Recorder::devices() const {
    return state_->catalog;
}
void* Recorder::notification() const {
    return state_->ready.get();
}
RecorderStatistics Recorder::statistics() const {
    std::lock_guard lock(state_->mutex);
    auto stats = state_->stats;
#ifdef PROCGLASS_WINDOWS_NVIDIA
    stats.nvidiaActive = state_->capture.snapshot().hardware.activeCounterSlot() < GpuPercentages::capacity;
#endif
    return stats;
}
Milliseconds Recorder::elapsed() const {
    return state_->clock.now().boot;
}
WorkloadCaptureStatus Recorder::workloadCaptureStatus() const {
    WorkloadCaptureStatus status;
    if (state_->work) {
        status.mode = WorkloadCaptureMode::windows;
        status.processIntervalMs = static_cast<std::uint16_t>(processPeriod(state_->fastWorkloads.load()).count());
    }
#ifdef PROCGLASS_WINDOWS_NVIDIA
    status.nvidiaIssue = state_->nvidiaIssue.load();
#ifdef PROCGLASS_WINDOWS_SAMPLER
    const auto access = state_->access.load();
    status.nvidiaScheduled = access == State::Access::scheduled;
    status.nvidiaHelper = status.nvidiaScheduled || access == State::Access::helper;
    status.nvidiaTask = state_->task.load();
    status.nvidiaTaskResult = state_->taskResult.load();
#endif
#endif
    return status;
}
void Recorder::setSamplingInterval(SamplingInterval interval) {
    if (state_->step.exchange(interval.step()) != interval.step())
        SetEvent(state_->control.get());
}
void Recorder::setFastWorkloads(bool fast) {
    if (state_->work && state_->fastWorkloads.exchange(fast) != fast)
        SetEvent(state_->control.get());
}
#ifdef PROCGLASS_WINDOWS_NVIDIA
#ifdef PROCGLASS_WINDOWS_SAMPLER
void Recorder::discoverNvidiaTask() {
    state_->task = detail::task::inspect();
}
void Recorder::configureNvidiaTask(NvidiaTaskAction action) {
    std::lock_guard lock(state_->mutex);
    const auto current = state_->task.load();
    const bool install = action == NvidiaTaskAction::install && current == NvidiaTask::missing;
    const bool remove = action == NvidiaTaskAction::remove && current == NvidiaTask::ready;
    if (state_->suspended || (!install && !remove) || !state_->startProfiler())
        return;
    state_->task = NvidiaTask::configuring;
    state_->taskResult = NvidiaTaskResult::none;
    state_->taskAction = action;
    state_->changeProfile();
}
bool Recorder::requestNvidiaElevation() {
    std::lock_guard lock(state_->mutex);
    if (state_->suspended || !state_->profileRequested || state_->requested.gpuBusy.count() != 1 ||
        !canRequestElevation(state_->nvidiaIssue.load()))
        return false;
    state_->startHelper();
    return true;
}
#endif
#ifdef PROCGLASS_WINDOWS_GENERATED
std::bitset<GpuPercentages::capacity> Recorder::compatibleNvidiaAdapters() const {
    std::bitset<GpuPercentages::capacity> compatible;
    const auto ids = state_->work ? state_->work->clients.adapters() : WddmClients(state_->gpu).adapters();
    for (size_t i = 0; i < state_->catalog.gpus.size() && i < ids.size(); ++i)
        if (ids[i] && std::ranges::count(ids, ids[i]) == 1 &&
            detail::canGenerateProfile({ids[i], state_->catalog.gpus[i].id}))
            compatible.set(i);
    return compatible;
}
#endif
void Recorder::setNvidiaCounters(bool enabled, [[maybe_unused]] bool askOnDenial) {
    std::lock_guard lock(state_->mutex);
    if (enabled == state_->profileRequested && (enabled || state_->nvidiaIssue == NvidiaIssue::none))
        return;
    if (enabled && !state_->startProfiler())
        return;
    state_->profileRequested = enabled;
    state_->changeProfile();
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (enabled && askOnDenial)
        state_->access = State::Access::askOnDenial;
#endif
}
#endif
void Recorder::setGraphLayout(const GraphLayout& layout) {
    const auto sources = resolveGraphs(layout, state_->catalog).tracking;
    std::lock_guard lock(state_->mutex);
    if (sources == state_->requested)
        return;
    state_->capture.retainSources(sources);
    if (state_->inFlight)
        state_->inFlight->intersect(sources);
    const bool gpuChanged = sources.gpuBusy != state_->requested.gpuBusy;
    if (gpuChanged || sources.vram != state_->requested.vram) {
        ++state_->gpuGeneration;
        if (state_->work)
            state_->work->capture.endClientGeneration(state_->clock.now().boot);
    }
    state_->requested = sources;
#ifdef PROCGLASS_WINDOWS_NVIDIA
    if (state_->profileRequested && gpuChanged)
        state_->changeProfile();
#endif
}
bool Recorder::readLatest(CpuSnapshot& destination, bool includeHardware, WorkloadHistory* workloads,
                          bool includeTrayHardware, RecorderDeadlines* deadlines) {
    std::lock_guard lock(state_->mutex);
    ResetEvent(state_->ready.get());
    if (deadlines)
        *deadlines = state_->deadlines;
    state_->capture.snapshot().publishTo(destination, includeHardware, includeTrayHardware);
    if (workloads && state_->work && workloads->publicationId() != state_->work->capture.history().publicationId())
        state_->work->capture.history().publishTo(*workloads);
    return !state_->failed;
}
void Recorder::inspectWorkloads(void* context, void (*inspect)(void*, const WorkloadHistory&),
                                RecorderDeadlines* deadlines) {
    std::lock_guard lock(state_->mutex);
    if (deadlines)
        *deadlines = state_->deadlines;
    if (state_->work)
        inspect(context, state_->work->capture.history());
}
} // namespace procglass::windows
