#include "collect/linux/CpuRecorder.hpp"
#include "collect/linux/CaptureSchedule.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <system_error>
#include <time.h>
#include <unistd.h>

namespace procglass {
using namespace std::chrono_literals;
namespace {
Milliseconds clockTime(clockid_t id) {
    timespec ts{};
    clock_gettime(id, &ts);
    return std::chrono::duration_cast<Milliseconds>(std::chrono::seconds(ts.tv_sec) +
                                                    std::chrono::nanoseconds(ts.tv_nsec));
}

void notify(int fd) {
    while (eventfd_write(fd, 1) < 0 && errno == EINTR) {
    }
}
bool waitForDeadline(int timer, int control, Milliseconds deadline) {
    const itimerspec schedule{{}, {deadline.count() / 1000, (deadline.count() % 1000) * 1000000}};
    if (timerfd_settime(timer, TFD_TIMER_ABSTIME, &schedule, nullptr) < 0)
        return false;
    pollfd input[]{{control, POLLIN, 0}, {timer, POLLIN, 0}};
    int count;
    do {
        count = poll(input, 2, -1);
    } while (count < 0 && errno == EINTR);
    if (count < 0)
        return false;
    for (const auto& source : input) {
        if (source.revents & (POLLERR | POLLHUP | POLLNVAL))
            return false;
        if (source.revents & POLLIN) {
            std::uint64_t signals;
            ssize_t bytes;
            do {
                bytes = read(source.fd, &signals, sizeof(signals));
            } while (bytes < 0 && errno == EINTR);
            if (bytes != sizeof(signals))
                return false;
        }
    }
    return true;
}
} // namespace

CpuCapture::CpuCapture(DeviceNames devices, long ticksPerSecond) : ticksPerSecond_(ticksPerSecond) {
    const auto defaults = resolveGraphs({}, devices);
    for (const auto& row : std::span(defaults.rows).first(defaults.count)) {
        if (row.resource == Resource::disk)
            defaultDisk_ = row.slot;
        if (row.resource == Resource::network)
            defaultInterface_ = row.slot;
    }
    snapshot_.hardware.setPrimaryIoDevices(defaultDisk_, defaultInterface_);
    snapshot_.devices = std::move(devices);
}

struct CpuRecorder::WorkloadSampler {
    ProcessScan tasks;
    CgroupScan groups;
    AttributionCapture capture{sysconf(_SC_CLK_TCK)};

    GpuClientScan clients;
    std::array<TrackedDisk, DeviceNames::maxIoDevices> disks;
    AttributionInput read(const std::optional<DeviceCounters>& disk, HardwareSampler& sampler,
                          const TrackingSources& sources, const HardwareReading* hardware) {
        AttributionInput input{};
        unsigned diskCount = 0;
        const auto& devices = sampler.devices();
        for (unsigned i = 0; i < devices.disks.size(); ++i) {
            if (!sources.disks[i] || devices.disks[i].name == devices.disk)
                continue;
            if (const auto reading = hardware ? hardware->disks[i] : sampler.readDisk(i))
                disks[diskCount++] = {i, reading->identity, reading->generation};
        }
        input.otherDisks = std::span(disks).first(diskCount);
        input.primaryDisk = sampler.defaultDisk();
        if (disk)
            input.disk = DiskStamp{disk->identity, disk->generation};
        sampler.readGpuClients(sources, clients);
        input.gpuClients = &clients;
        input.coverage.processScan = tasks.sample();
        input.coverage.groupScan = groups.sample(disk ? std::optional(disk->identity) : std::nullopt, input.otherDisks);
        input.processes = tasks.processes();
        input.groups = groups.groups();
        input.coverage.missedProcesses = tasks.coverage().missed;
        input.coverage.missedGroups = groups.coverage().missed;
        input.coverage.missingTaskIo = tasks.coverage().missingIo;
        input.coverage.missingGroupIo = groups.coverage().missingIo;
        input.coverage.omitted = tasks.coverage().overflow + groups.coverage().overflow;
        return input;
    }
};
CpuRecorder::CpuRecorder(bool workloads, const GraphLayout& layout)
    : requestedTracking_(resolveGraphs(layout, sampler_.devices()).tracking),
      capture_(sampler_.devices(), sysconf(_SC_CLK_TCK)) {
    if (workloads)
        workloads_ = std::make_unique<WorkloadSampler>();
}

void CpuSnapshot::publishTo(CpuSnapshot& destination, bool includeHardware) const {
    destination.end = end;
    destination.history = history;
    if (includeHardware) {
        destination.hardware = hardware;
        destination.devices = devices;
        destination.stacks.syncFrom(stacks);
    }
}

void CpuCapture::appendStack(Milliseconds end, std::span<const std::optional<CpuCounters>> logical) {
    if (logical.empty() || logical.size() != previousLogical_.size())
        return;
    units_.resize(logical.size());
    for (std::size_t id = 0; id < logical.size(); ++id) {
        const auto& before = previousLogical_[id];
        const auto& after = logical[id];
        // A topology change inside this interval makes its capacity unknown.
        if (before.has_value() != after.has_value())
            return;
        if (!after) {
            units_[id] = CpuStackHistory::offline;
            continue;
        }
        const auto busy = cpuBusyFraction(*before, *after);
        if (!busy)
            return;
        units_[id] = static_cast<std::uint8_t>(std::lround(*busy * CpuStackHistory::full));
    }
    (void)snapshot_.stacks.append(snapshot_.end, end, units_);
}

void CpuCapture::retainSources(const TrackingSources& sources, HardwareReading* inFlight) {
    previousHardware_.retainSources(sources, defaultDisk_, defaultInterface_);
    if (!sources.cpuDetails)
        previousLogical_.clear();
    if (inFlight)
        inFlight->retainSources(sources, defaultDisk_, defaultInterface_);
}
void CpuCapture::observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters,
                         const HardwareReading& hardware, SamplingInterval interval,
                         std::span<const std::optional<CpuCounters>> logical) {
    if (logical.size() > CpuStackHistory::maxWidth)
        logical = {};
    const auto elapsed = bootTime - snapshot_.end;
    const auto awake = awakeTime - lastAwake_;
    if (elapsed < 0ms || awake < 0ms)
        return;
    if (interval != previousInterval_) {
        const auto capacity = 1 + CpuSnapshot::retention / interval.duration();
        snapshot_.hardware.ensureCapacity(capacity);
        snapshot_.history.ensureCapacity(capacity);
    }
    const auto expected = std::max(interval.duration(), previousInterval_.duration());
    previousInterval_ = interval;
    if (elapsed > 0ms && elapsed <= 2 * expected && std::abs((elapsed - awake).count()) <= 2) {
        auto interval = hardwareInterval(snapshot_.end, bootTime, previousHardware_, hardware);
        if (previous_ && counters) {
            if (auto busy = cpuBusyFraction(*previous_, *counters)) {
                (void)snapshot_.history.append({snapshot_.end, bootTime, *busy});
                interval.measured[Metric::cpu] = *busy;
                appendStack(bootTime, logical);
                if (ticksPerSecond_ > 0 && counters->stealTicks >= previous_->stealTicks) {
                    const auto busyTicks = counters->busyTicks - previous_->busyTicks;
                    const auto stolen = counters->stealTicks - previous_->stealTicks;
                    if (busyTicks >= stolen)
                        interval.measured[Metric::cores] =
                            static_cast<double>(busyTicks - stolen) / ticksPerSecond_ * 1000.0 / elapsed.count();
                }
            }
        }
        (void)snapshot_.hardware.append(interval);
        const auto appendRates = [&](Resource resource, const auto& before, const auto& after, unsigned primary,
                                     unsigned bytes, std::size_t count) {
            for (std::size_t i = 0; i < std::min(count, after.size()); ++i) {
                if (i == primary || !before[i] || !after[i])
                    continue;
                if (const auto rate = transferRates(*before[i], *after[i], elapsed, bytes))
                    snapshot_.hardware.appendIo(
                        resource, i, {snapshot_.end, bootTime, rate->readBytesPerSecond, rate->writtenBytesPerSecond});
            }
        };
        appendRates(Resource::disk, previousHardware_.disks, hardware.disks, defaultDisk_, 512,
                    snapshot_.devices.disks.size());
        appendRates(Resource::network, previousHardware_.interfaces, hardware.interfaces, defaultInterface_, 1,
                    snapshot_.devices.interfaces.size());
        const auto count = std::min(snapshot_.devices.gpus.size(), hardware.vram.size());
        for (std::size_t i = 0; i < count; ++i)
            snapshot_.hardware.observeVram(i, snapshot_.end, bootTime, previousHardware_.vram[i], hardware.vram[i]);
    }
    previousLogical_.assign(logical.begin(), logical.end());
    snapshot_.stacks.discardBefore(bootTime - CpuSnapshot::retention);
    previousHardware_ = hardware;
    snapshot_.hardware.discardBefore(bootTime - CpuSnapshot::retention);
    snapshot_.end = bootTime;
    snapshot_.history.discardBefore(bootTime - CpuSnapshot::retention);
    lastAwake_ = awakeTime;
    previous_ = counters;
}

std::expected<std::unique_ptr<CpuRecorder>, std::string> CpuRecorder::start(bool workloads, const GraphLayout& layout) {
    auto recorder = std::unique_ptr<CpuRecorder>(new CpuRecorder(workloads, layout));
    recorder->timer_ = timerfd_create(CLOCK_BOOTTIME, TFD_CLOEXEC);
    recorder->ready_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    recorder->control_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (recorder->timer_ < 0 || recorder->ready_ < 0 || recorder->control_ < 0)
        return std::unexpected("Cannot create CPU recorder event descriptors");
    try {
        recorder->worker_ = std::thread(&CpuRecorder::collect, recorder.get());
    } catch (const std::system_error& error) {
        return std::unexpected(std::string(error.what()));
    }
    return recorder;
}

CpuRecorder::~CpuRecorder() {
    if (worker_.joinable()) {
        requestedStep_.store(0);
        notify(control_);
        worker_.join();
    }
    for (int fd : {timer_, ready_, control_})
        if (fd >= 0)
            close(fd);
}

void CpuRecorder::setSamplingInterval(SamplingInterval interval) {
    if (requestedStep_.exchange(interval.step()) != interval.step())
        notify(control_);
}

void CpuRecorder::setGraphLayout(const GraphLayout& layout) {
    const auto next = resolveGraphs(layout, sampler_.devices()).tracking;
    std::lock_guard lock(mutex_);
    if (requestedTracking_ == next)
        return;
    capture_.retainSources(next);
    continuousWorkSources_.intersect(next);
    if (workInFlight_)
        workInFlight_->intersect(next);
    if (inFlight_)
        inFlight_->intersect(next);
    requestedTracking_ = next;
}

void CpuRecorder::collect() {
    const auto bootOrigin = clockTime(CLOCK_BOOTTIME);
    const auto awakeOrigin = clockTime(CLOCK_MONOTONIC);
    CaptureSchedule schedule{bool(workloads_)};
    LogicalCpuCounters logical;
    do {
        const int step = requestedStep_.load();
        if (step == 0)
            return;
        const SamplingInterval interval{step};
        const auto elapsed = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        schedule.setInterval(interval, elapsed);
        const auto due = schedule.takeDue(elapsed);
        if (!due.hardware && !due.workloads)
            continue;
        HardwareReading hardware;
        std::optional<CpuCounters> cpu;
        TrackingSources sources;
        {
            std::lock_guard lock(mutex_);
            sources = requestedTracking_;
            if (due.hardware)
                inFlight_ = sources;
            if (due.workloads)
                workInFlight_ = sources;
        }
        if (due.hardware) {
            sampler_.setTracking(sources);
            if (!sources.cpuDetails)
                logical.clear();
            if (const auto value = readSystemCpu(sources.cpuDetails ? &logical : nullptr))
                cpu = *value;
            hardware = sampler_.read();
        }
        const auto boot = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        const auto awake = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
        std::optional<AttributionInput> work;
        Milliseconds workBoot{}, workAwake{};
        if (due.workloads) {
            const auto primary = sampler_.defaultDisk();
            const auto disk = primary < DeviceNames::maxIoDevices && sources.disks[primary]
                                  ? (due.hardware ? hardware.disk : sampler_.readDisk())
                                  : std::nullopt;
            work = workloads_->read(disk, sampler_, sources, due.hardware ? &hardware : nullptr);
            workBoot = (boot + clockTime(CLOCK_BOOTTIME) - bootOrigin) / 2;
            workAwake = (awake + clockTime(CLOCK_MONOTONIC) - awakeOrigin) / 2;
        }
        {
            std::lock_guard lock(mutex_);
            if (work) {
                continuousWorkSources_.intersect(*workInFlight_);
                work->continuous = &continuousWorkSources_;
                workloads_->capture.observe(workBoot, workAwake, *work);
                continuousWorkSources_ = *workInFlight_;
                workInFlight_.reset();
            }
            if (due.hardware) {
                if (*inFlight_ != sources) {
                    capture_.retainSources(*inFlight_, &hardware);
                    if (!inFlight_->cpuDetails)
                        logical.clear();
                }
                inFlight_.reset();
                capture_.observe(boot, awake, cpu, hardware, interval, logical);
            }
        }
        notify(ready_);
    } while (waitForDeadline(timer_, control_, bootOrigin + schedule.nextDeadline()));
    {
        std::lock_guard lock(mutex_);
        failed_ = true;
    }
    notify(ready_);
}

bool CpuRecorder::readLatest(CpuSnapshot& destination, bool includeHardware, WorkloadHistory* workloads) {
    eventfd_t count{};
    while (eventfd_read(ready_, &count) < 0 && errno == EINTR) {
    }
    std::lock_guard lock(mutex_);
    capture_.snapshot().publishTo(destination, includeHardware);
    if (workloads && workloads_ && workloads->latestFrameId() != workloads_->capture.history().latestFrameId())
        workloads_->capture.history().publishTo(*workloads);
    return !failed_;
}
} // namespace procglass
