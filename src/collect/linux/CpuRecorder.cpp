#include "collect/linux/CpuRecorder.hpp"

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

void CpuCapture::observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters) {
    const auto elapsed = bootTime - snapshot_.end;
    const auto awake = awakeTime - lastAwake_;
    if (elapsed < 0ms || awake < 0ms)
        return;
    if (previous_ && counters && elapsed > 0ms && elapsed <= 2s && std::abs((elapsed - awake).count()) <= 2) {
        if (auto busy = cpuBusyFraction(*previous_, *counters)) {
            (void)snapshot_.history.append({snapshot_.end, bootTime, *busy});
        }
    }
    snapshot_.end = bootTime;
    snapshot_.history.discardBefore(bootTime - CpuSnapshot::retention);
    lastAwake_ = awakeTime;
    previous_ = counters;
}

std::expected<std::unique_ptr<CpuRecorder>, std::string> CpuRecorder::start() {
    auto recorder = std::unique_ptr<CpuRecorder>(new CpuRecorder);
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
        const auto boot = clockTime(CLOCK_BOOTTIME) - bootOrigin;
        const auto awake = clockTime(CLOCK_MONOTONIC) - awakeOrigin;
        {
            std::lock_guard lock(mutex_);
            capture_.observe(boot, awake, value ? std::optional(*value) : std::nullopt);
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

bool CpuRecorder::readLatest(CpuSnapshot& destination) {
    eventfd_t count{};
    while (eventfd_read(ready_, &count) < 0 && errno == EINTR) {
    }
    std::lock_guard lock(mutex_);
    destination = capture_.snapshot();
    return !failed_;
}
} // namespace procglass
