#include "collect/linux/CpuRecorder.hpp"
#include "collect/linux/CaptureSchedule.hpp"

#include <cerrno>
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
    snapshot_.devices = std::move(devices);
}

struct CpuRecorder::WorkloadSampler {
    ProcessScan tasks;
    CgroupScan groups;
    AttributionCapture capture{sysconf(_SC_CLK_TCK)};

    AttributionInput read(const std::optional<DeviceCounters>& disk) {
        AttributionInput input{};
        if (disk)
            input.disk = DiskStamp{disk->identity, disk->generation};
        input.coverage.processScan = tasks.sample();
        input.coverage.groupScan = groups.sample(disk ? std::optional(disk->identity) : std::nullopt);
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
CpuRecorder::CpuRecorder(bool workloads) : capture_(sampler_.devices(), sysconf(_SC_CLK_TCK)) {
    if (workloads)
        workloads_ = std::make_unique<WorkloadSampler>();
}

void CpuCapture::observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters,
                         const HardwareReading& hardware, SamplingInterval interval) {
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
    }
    previousHardware_ = hardware;
    snapshot_.hardware.discardBefore(bootTime - CpuSnapshot::retention);
    snapshot_.end = bootTime;
    snapshot_.history.discardBefore(bootTime - CpuSnapshot::retention);
    lastAwake_ = awakeTime;
    previous_ = counters;
}

std::expected<std::unique_ptr<CpuRecorder>, std::string> CpuRecorder::start(bool workloads) {
    auto recorder = std::unique_ptr<CpuRecorder>(new CpuRecorder(workloads));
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

void CpuRecorder::collect() {
    const auto bootOrigin = clockTime(CLOCK_BOOTTIME);
    const auto awakeOrigin = clockTime(CLOCK_MONOTONIC);
    CaptureSchedule schedule{bool(workloads_)};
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
        if (due.hardware) {
            if (const auto value = readSystemCpu())
                cpu = *value;
            hardware = sampler_.read();
        }
        const auto boot = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        const auto awake = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
        std::optional<AttributionInput> work;
        Milliseconds workBoot{}, workAwake{};
        if (due.workloads) {
            work = workloads_->read(due.hardware ? hardware.disk : sampler_.readDisk());
            workBoot = (boot + clockTime(CLOCK_BOOTTIME) - bootOrigin) / 2;
            workAwake = (awake + clockTime(CLOCK_MONOTONIC) - awakeOrigin) / 2;
        }
        {
            std::lock_guard lock(mutex_);
            if (work)
                workloads_->capture.observe(workBoot, workAwake, *work);
            if (due.hardware)
                capture_.observe(boot, awake, cpu, hardware, interval);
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
    const auto& current = capture_.snapshot();
    destination.end = current.end;
    destination.history = current.history;
    if (includeHardware) {
        destination.hardware = current.hardware;
        destination.devices = current.devices;
    }
    if (workloads && workloads_ && workloads->revision() != workloads_->capture.history().revision())
        *workloads = workloads_->capture.history();
    return !failed_;
}
} // namespace procglass
