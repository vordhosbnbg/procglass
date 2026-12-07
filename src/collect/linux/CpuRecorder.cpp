#include "collect/linux/CpuRecorder.hpp"
#include "collect/linux/AttributionCapture.hpp"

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
} // namespace

CpuCapture::CpuCapture(DeviceNames devices, long ticksPerSecond) : ticksPerSecond_(ticksPerSecond) {
    snapshot_.devices = std::move(devices);
}

struct CpuRecorder::WorkloadSampler {
    ProcessScan tasks;
    CgroupScan groups;
    AttributionCapture capture{sysconf(_SC_CLK_TCK)};
    Milliseconds next{};

    AttributionInput read(const HardwareReading& hardware) {
        AttributionInput input{};
        if (hardware.disk)
            input.disk = DiskStamp{hardware.disk->identity, hardware.disk->generation};
        input.coverage.processScan = tasks.sample();
        input.coverage.groupScan = groups.sample(hardware.disk ? std::optional(hardware.disk->identity) : std::nullopt);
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
    recorder->stop_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (recorder->timer_ < 0 || recorder->ready_ < 0 || recorder->stop_ < 0)
        return std::unexpected("Cannot create CPU recorder event descriptors");
    const itimerspec schedule{{1, 0}, {1, 0}};
    if (timerfd_settime(recorder->timer_, 0, &schedule, nullptr) < 0)
        return std::unexpected("Cannot arm CPU recorder timer");
    try {
        recorder->worker_ = std::thread(&CpuRecorder::collect, recorder.get());
    } catch (const std::system_error& error) {
        return std::unexpected(std::string(error.what()));
    }
    return recorder;
}

CpuRecorder::~CpuRecorder() {
    if (worker_.joinable()) {
        notify(stop_);
        worker_.join();
    }
    for (int fd : {timer_, ready_, stop_})
        if (fd >= 0)
            close(fd);
}

void CpuRecorder::collect() {
    const auto bootOrigin = clockTime(CLOCK_BOOTTIME);
    const auto awakeOrigin = clockTime(CLOCK_MONOTONIC);
    pollfd input[]{{stop_, POLLIN, 0}, {timer_, POLLIN, 0}};
    for (;;) {
        const auto value = readSystemCpu();
        const auto hardware = sampler_.read();
        const auto boot = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        const auto awake = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
        std::optional<AttributionInput> work;
        Milliseconds workBoot{}, workAwake{};
        // Share the hardware timer. Midpoint timestamps bound the error from sequential /proc and cgroup reads.
        if (workloads_ && boot + 50ms >= workloads_->next) {
            work = workloads_->read(hardware);
            workBoot = (boot + clockTime(CLOCK_BOOTTIME) - bootOrigin) / 2;
            workAwake = (awake + clockTime(CLOCK_MONOTONIC) - awakeOrigin) / 2;
            const auto period = AttributionCapture::cadence;
            workloads_->next = ((boot + 50ms) / period + 1) * period;
        }
        {
            std::lock_guard lock(mutex_);
            if (work)
                workloads_->capture.observe(workBoot, workAwake, *work);
            capture_.observe(boot, awake, value ? std::optional(*value) : std::nullopt, hardware);
        }
        notify(ready_);
        int n;
        do {
            n = poll(input, 2, -1);
        } while (n < 0 && errno == EINTR);
        if (n > 0 && input[0].revents)
            return;
        std::uint64_t expirations{};
        ssize_t bytes = -1;
        if (n > 0 && (input[1].revents & POLLIN)) {
            do {
                bytes = read(timer_, &expirations, sizeof(expirations));
            } while (bytes < 0 && errno == EINTR);
        }
        if (bytes != sizeof(expirations))
            break;
    }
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
