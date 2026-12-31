#include "collect/linux/CpuRecorder.hpp"
#include "collect/CaptureSchedule.hpp"
#include "collect/linux/CollectorProtocol.hpp"
#include "core/WorkloadHistory.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

using namespace std::chrono_literals;
using namespace procglass;

bool independentDeadlines() {
    CaptureSchedule schedule{true};
    schedule.setInterval(SamplingInterval{19}, 0ms);
    const auto baseline = schedule.takeDue(0ms);
    if (baseline.hardware != 0ms || baseline.workloads != 0ms || baseline.services != 0ms)
        return false;
    for (auto time : {4s, 8s}) {
        if (schedule.nextDeadline() != time)
            return false;
        const auto due = schedule.takeDue(time);
        if (due.hardware || due.workloads != time || due.services != time)
            return false;
    }
    const auto slow = schedule.takeDue(10s);
    if (slow.hardware != 10s || slow.workloads)
        return false;
    schedule.setInterval(SamplingInterval{1}, 11999ms);
    const auto fast = schedule.takeDue(11999ms);
    if (fast.hardware != 11999ms || fast.workloads || schedule.nextDeadline() != 12s)
        return false;
    const auto workload = schedule.takeDue(12s);
    if (workload.hardware || workload.workloads != 12s || schedule.nextDeadline() != 12099ms)
        return false;
    CaptureSchedule hardwareOnly{false};
    const auto first = hardwareOnly.takeDue(0ms);
    if (first.hardware != 0ms || first.workloads || first.services || hardwareOnly.nextDeadline() != 100ms)
        return false;
    hardwareOnly.setInterval(SamplingInterval{19}, 0ms);
    if (hardwareOnly.nextDeadline() != 10s)
        return false;
    CaptureSchedule mixed{true, 100ms, AttributionCapture::fastServiceCadence};
    mixed.setInterval(SamplingInterval{19}, 0ms);
    for (unsigned tick = 0; tick <= 41; ++tick) {
        const auto now = tick * 100ms;
        const auto due = mixed.takeDue(now);
        if (due.workloads != now || due.services.has_value() != (tick % 5 == 0) ||
            (due.services && due.services != now) || due.hardware.has_value() != (tick == 0) ||
            mixed.nextDeadline() != now + 100ms)
            return false;
    }
    const auto late = mixed.takeDue(7350ms);
    if (late.hardware || late.workloads != 7300ms || late.services != 7s || mixed.nextDeadline() != 7400ms)
        return false;
    CaptureSchedule clients{true, 100ms, 500ms, true};
    for (unsigned tick = 0; tick <= 20; ++tick) {
        const auto now = tick * 100ms;
        const auto due = clients.takeDue(now);
        if (due.hardware != now || due.workloads != now || due.services.has_value() != (tick % 5 == 0) ||
            due.gpuUsage.has_value() != (tick % 10 == 0) || due.gpuMemory.has_value() != (tick % 20 == 1) ||
            (due.gpuUsage && due.gpuUsage != now) || (due.gpuMemory && due.gpuMemory != now))
            return false;
    }
    CaptureSchedule ordinary{true, 4s, 4s, true};
    for (const auto now : {0ms, 1000ms, 2000ms, 4000ms}) {
        const auto due = ordinary.takeDue(now);
        if (due.gpuUsage.has_value() != (now % 4s == 0ms) || due.gpuMemory != due.gpuUsage)
            return false;
    }
    CaptureSchedule switching{true, std::nullopt, 4s, true};
    switching.setInterval(SamplingInterval{19}, 0ms);
    const auto slowStart = switching.takeDue(0ms);
    if (slowStart.workloads || slowStart.services != 0ms || slowStart.gpuUsage != 0ms || slowStart.gpuMemory != 0ms ||
        switching.nextDeadline() != 4s)
        return false;
    switching.setServicePeriod(500ms, 250ms);
    if (switching.nextDeadline() != 500ms)
        return false;
    const auto fastService = switching.takeDue(500ms);
    const auto fastGpu = switching.takeDue(1s);
    const auto fastVram = switching.takeDue(2100ms);
    if (fastService.services != 500ms || fastService.gpuUsage || fastGpu.gpuUsage != 1s || fastGpu.gpuMemory ||
        fastVram.gpuMemory != 2100ms)
        return false;
    switching.setServicePeriod(4s, 2200ms);
    if (switching.nextDeadline() != 6s || switching.takeDue(4s).services || switching.takeDue(6s).services != 6s)
        return false;
    return true;
}

bool variableIntervals() {
    CpuCapture capture;
    constexpr SamplingInterval fast{1}, slow{19};
    for (int step = 1; step <= 19; ++step) {
        const auto expected = step <= 10 ? step * 100ms : (step - 9) * 1s;
        if (SamplingInterval{step}.duration() != expected)
            return false;
    }
    CpuCounters counters{100, 100};
    auto sample = [&](Milliseconds t, SamplingInterval interval) {
        ++counters.busyTicks;
        capture.observe(t, t, counters, {}, interval);
    };
    for (int i = 0; i <= 350; ++i)
        sample(i * 1s, SamplingInterval{10});
    sample(350100ms, fast);
    if (!capture.snapshot().hardware.at(51s) || capture.snapshot().history.summarize(51s, 350s).covered != 299s)
        return false;
    for (int i = 2; i <= 3000; ++i)
        sample(350s + i * 100ms, fast);
    const auto& snapshot = capture.snapshot();
    if (snapshot.history.summarize(350s, 650s).covered != 300s || !snapshot.hardware.at(350s))
        return false;
    sample(660s, slow);
    sample(670s, slow);
    sample(691s, slow);
    return snapshot.history.summarize(650s, 691s).covered == 20s && !snapshot.hardware.at(680s);
}
bool logicalCapture() {
    CpuCapture capture;
    CpuSnapshot reader, tray;
    LogicalCpuCounters logical{CpuCounters{0, 0}, std::nullopt, CpuCounters{0, 0}};
    auto sample = [&](int step) {
        capture.observe(step * 100ms, step * 100ms, CpuCounters{unsigned(step * 10), unsigned(step * 10)}, {}, {},
                        logical);
    };
    sample(0);
    logical[0]->busyTicks = 10;
    logical[2]->idleTicks = 10;
    sample(1);
    capture.snapshot().publishTo(reader, true);
    capture.snapshot().publishTo(tray, false);
    const auto* f = reader.stacks.at(0ms);
    const std::uint8_t expected[]{CpuStackHistory::full, CpuStackHistory::offline, 0};
    if (!f || f->online != 2 || f->machineFraction() != .5 || !std::ranges::equal(reader.stacks.values(*f), expected) ||
        tray.stacks.at(0ms))
        return false;
    logical[0].reset();
    logical[2]->idleTicks += 10;
    sample(2);
    logical[2]->idleTicks += 10;
    sample(3);
    logical[0] = CpuCounters{100, 0};
    logical[2]->idleTicks += 10;
    sample(4);
    logical[0]->idleTicks += 10;
    logical[2]->busyTicks += 10;
    sample(5);
    logical[2]->busyTicks = 0; // Regressing counters must not produce a stack.
    sample(6);
    capture.snapshot().publishTo(tray, true);
    const auto* recovered = tray.stacks.at(400ms);
    return !tray.stacks.at(100ms) && tray.stacks.at(200ms) && tray.stacks.at(200ms)->online == 1 &&
           !tray.stacks.at(300ms) && recovered && recovered->online == 2 &&
           tray.stacks.values(*recovered)[2] == CpuStackHistory::full && !tray.stacks.at(500ms) &&
           !reader.stacks.at(200ms);
}
bool asynchronousWorkloads() {
    using namespace procglass::collector;
    char directory[] = "/tmp/procglass-recorder-XXXXXX";
    if (!mkdtemp(directory))
        return false;
    sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory);
    struct Endpoint {
        const sockaddr_un& address;
        const char* directory;
        int listenFd{-1}, peer{-1};
        ~Endpoint() {
            if (peer >= 0)
                close(peer);
            if (listenFd >= 0)
                close(listenFd);
            unlink(address.sun_path);
            rmdir(directory);
        }
    } endpoint{address, directory};
    endpoint.listenFd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (endpoint.listenFd < 0 ||
        bind(endpoint.listenFd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0)
        return false;
    const auto missingSocket = std::string(directory) + "/missing";
    const auto reports = [](std::string_view path, CollectorIssue expected) {
        auto recorder = CpuRecorder::start(true, {}, {.fast = true, .collectorSocket = path});
        if (!recorder)
            return false;
        const auto until = std::chrono::steady_clock::now() + 1s;
        while (std::chrono::steady_clock::now() < until) {
            const auto status = (*recorder)->workloadCaptureStatus();
            if (status.issue != CollectorIssue::none)
                return status.mode == WorkloadCaptureMode::fallback && status.processIntervalMs == 4000 &&
                       status.issue == expected;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    };
    if (!reports(missingSocket, CollectorIssue::missingSocket) ||
        !reports(address.sun_path, CollectorIssue::inactiveSocket) || listen(endpoint.listenFd, 1) < 0)
        return false;
    if (geteuid() != 0 &&
        (chmod(address.sun_path, 0000) < 0 || !reports(address.sun_path, CollectorIssue::accessDenied) ||
         chmod(address.sun_path, 0600) < 0))
        return false;
    // Linux runners can have only virtual devices. Track loopback explicitly for this fixture.
    struct stat ns{};
    const auto index = if_nametoindex("lo");
    if (!index || stat("/proc/self/ns/net", &ns) || setenv("PROCGLASS_INTERFACE", "lo", 1))
        return false;
    auto recorder = CpuRecorder::start(true, {},
                                       {.fast = true,
                                        .collectorSocket = missingSocket,
                                        .kernelMembership = true,
                                        .kernelResident = true,
                                        .kernelDeviceIo = true,
                                        .alternateCollectorSocket = address.sun_path});
    if (!recorder)
        return false;

    const auto readable = [](int fd, int timeout) {
        pollfd event{fd, POLLIN, 0};
        return poll(&event, 1, timeout) == 1 && (event.revents & POLLIN);
    };
    if (!readable(endpoint.listenFd, 3000))
        return false;
    endpoint.peer = accept4(endpoint.listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (endpoint.peer < 0)
        return false;

    const auto stamp = [](clockid_t clock) {
        timespec ts{};
        clock_gettime(clock, &ts);
        return std::uint64_t{1000000000} * ts.tv_sec + ts.tv_nsec;
    };
    constexpr std::uint64_t residentBytes = 16 * 1024 * 1024;
    const auto respond = [&](unsigned sample, bool hasRss = true) {
        if (!readable(endpoint.peer, 1000))
            return false;
        const auto request = receiveRequest(endpoint.peer);
        if (!request || request->fields != (cpu | cgroup | (hasRss ? resident | deviceIo : 0u)))
            return false;
        if (sample == 1)
            std::this_thread::sleep_for(200ms); // Allow a cold service to start while procfs is active.
        const auto boot = stamp(CLOCK_BOOTTIME);
        const auto awake = stamp(CLOCK_MONOTONIC);
        const ProcessCounters row{.startTicks = 1,
                                  .cpuNs = sample * 50000000u,
                                  .residentBytes = residentBytes,
                                  .swapBytes = hasRss ? 8192u : 0u,
                                  .swapAvailable = hasRss,
                                  .pid = 1,
                                  .available = cpu | (hasRss && sample != 4 ? resident : 0u)};
        IoBatch io{};
        io.sources = collector::network;
        io.count = 2;
        io.records[0] = {1, index, ns.st_ino, sample * 100u, sample * 200u, 1, collector::network};
        // An identical interface index in a different network namespace must never contribute.
        io.records[1] = {1, index, ns.st_ino + 1, sample * 500u, sample * 1000u, 1, collector::network};
        return bool(sendSnapshot(endpoint.peer,
                                 {.request = *request,
                                  .bootBeginNs = boot,
                                  .bootEndNs = boot,
                                  .awakeBeginNs = awake,
                                  .awakeEndNs = awake,
                                  .count = 1},
                                 {&row, 1}, hasRss ? &io : nullptr));
    };
    for (unsigned sample = 1; sample <= 4; ++sample)
        if (!respond(sample))
            return false;
    // Hold a desktop inspection across several *completed* requests. A producer waiting
    // for the reader would never send the next one. Its published view must stay frozen.
    struct Inspection {
        decltype(respond)& reply;
        std::uint64_t publication{};
        std::size_t frames{};
        bool stable{};
    } inspection{respond};
    (*recorder)->inspectWorkloads(&inspection, [](void* context, const WorkloadHistory& view) {
        auto& check = *static_cast<Inspection*>(context);
        check.publication = view.publicationId();
        check.frames = view.frameCount();
        for (unsigned sample = 5; sample <= 8; ++sample)
            if (!check.reply(sample))
                return;
        check.stable = view.publicationId() == check.publication && view.frameCount() == check.frames;
    });
    if (!inspection.stable)
        return false;
    CpuSnapshot hardware;
    WorkloadHistory history{WorkloadHistory::fastFrameLimit};
    // Leave the next request unanswered while hardware capture keeps running.
    if (!readable(endpoint.peer, 1000) || !receiveRequest(endpoint.peer))
        return false;
    const auto active = (*recorder)->workloadCaptureStatus();
    if (active.mode != WorkloadCaptureMode::bpf || active.processIntervalMs != 100 ||
        active.issue != CollectorIssue::none)
        return false;
    // Coalescing display updates must retain the intervening workload and hardware frames.
    if (!(*recorder)->readLatest(hardware, true, &history) || history.publicationId() == inspection.publication ||
        history.frameCount() < inspection.frames + 3)
        return false;
    const auto earlier = history.frame(inspection.frames).end;
    const auto later = history.frame(history.frameCount() - 1).end;
    if (hardware.history.summarize(earlier, later).covered <= 0ms)
        return false;
    // The request can reach the socket before its hardware publication reaches the reader.
    bool sawPending = hardware.workloadPending;
    Milliseconds latestBpf{};
    bool startupFallback = false, hadCpu = false, hadResident = false, missingResident = false, gap = false,
         fallback = false;
    const auto end = std::chrono::steady_clock::now() + 2500ms;
    while (std::chrono::steady_clock::now() < end) {
        if (!readable((*recorder)->notificationFd(), 250) || !(*recorder)->readLatest(hardware, true, &history))
            continue;
        sawPending |= hardware.workloadPending;
        for (std::size_t n = 0; n < history.frameCount(); ++n) {
            const auto& frame = history.frame(n);
            if (frame.coverage.source == WorkloadCounterSource::bpf) {
                latestBpf = frame.end;
                if (!frame.samples.empty() && std::isfinite(frame.samples.front().cpuCores)) {
                    hadCpu = true;
                    // Two replies can land in the same millisecond after cold activation. Each
                    // 50 ms of cumulative CPU corresponds to 300 bytes on this interface.
                    const auto expected = frame.samples.front().cpuCores * 6000.;
                    if (frame.transfers.size() != 1 || !frame.transfers.front().network ||
                        std::abs(frame.transfers.front().rate() - expected) > expected * 1e-6)
                        return false;
                    const auto value = frame.samples.front().residentBytes;
                    if (frame.samples.front().swapBytes(frame.coverage.source) != 8192)
                        return false;
                    hadResident |= value == residentBytes;
                    missingResident |= !std::isfinite(value);
                }
            } else if (frame.coverage.source == WorkloadCounterSource::missing) {
                gap = true;
            } else if (frame.coverage.source == WorkloadCounterSource::procfs && frame.coverage.processScan &&
                       frame.begin == frame.end) {
                (gap ? fallback : startupFallback) = true;
            }
        }
        if (startupFallback && hadCpu && hadResident && missingResident && gap && fallback &&
            hardware.end - latestBpf >= 100ms)
            break;
    }
    if (!sawPending || hardware.workloadPending ||
        !(startupFallback && hadCpu && hadResident && missingResident && gap && fallback) ||
        !readable(endpoint.listenFd, 2000))
        return false;
    const auto timedOut = (*recorder)->workloadCaptureStatus();
    if (timedOut.mode != WorkloadCaptureMode::fallback || timedOut.processIntervalMs != 4000 ||
        timedOut.issue != CollectorIssue::timedOut)
        return false;
    close(endpoint.peer);
    endpoint.peer = accept4(endpoint.listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (endpoint.peer < 0 || !readable(endpoint.peer, 1000))
        return false;
    const auto newFields = receiveRequest(endpoint.peer);
    if (!newFields || newFields->fields != (cpu | cgroup | resident | deviceIo))
        return false;
    close(endpoint.peer);
    endpoint.peer = -1;
    if (!readable(endpoint.listenFd, 1000))
        return false;
    endpoint.peer = accept4(endpoint.listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (endpoint.peer < 0 || !readable(endpoint.peer, 1000))
        return false;
    const auto unsupported = receiveRequest(endpoint.peer);
    if (!unsupported || unsupported->fields != (cpu | cgroup | resident))
        return false;
    // An older helper closes the connection on a request containing an unknown field.
    close(endpoint.peer);
    endpoint.peer = -1;
    if (!readable(endpoint.listenFd, 1000))
        return false;
    endpoint.peer = accept4(endpoint.listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (endpoint.peer < 0 || !respond(9, false))
        return false;
    const auto retryEnd = std::chrono::steady_clock::now() + 1s;
    bool recovered = false;
    while (!recovered && std::chrono::steady_clock::now() < retryEnd) {
        if (readable((*recorder)->notificationFd(), 250) && (*recorder)->readLatest(hardware, true, &history)) {
            const auto& latest = history.frame(history.frameCount() - 1);
            if (latest.coverage.source == WorkloadCounterSource::bpf && latest.end > latestBpf)
                recovered =
                    latest.begin == latest.end && (*recorder)->workloadCaptureStatus().mode == WorkloadCaptureMode::bpf;
        }
    }
    if (!recovered || !readable(endpoint.peer, 1000))
        return false;
    const auto request = receiveRequest(endpoint.peer);
    if (!request || !sendSnapshot(endpoint.peer, {.request = *request, .status = Status::unavailable}, {}))
        return false;
    const auto rejectEnd = std::chrono::steady_clock::now() + 1s;
    while (std::chrono::steady_clock::now() < rejectEnd) {
        if (readable((*recorder)->notificationFd(), 250) && (*recorder)->readLatest(hardware, true, &history)) {
            const auto status = (*recorder)->workloadCaptureStatus();
            if (status.mode == WorkloadCaptureMode::fallback && status.issue == CollectorIssue::rejectedSnapshot)
                return status.processIntervalMs == 4000;
        }
    }
    return false;
}

int main() {
    if (!variableIntervals() || !independentDeadlines() || !logicalCapture() || !asynchronousWorkloads())
        return 1;
    {
        const auto off = CpuRecorder::start();
        const auto explicitProcfs = CpuRecorder::start(true);
        if (!off || (*off)->workloadCaptureStatus().mode != WorkloadCaptureMode::off || !explicitProcfs ||
            (*explicitProcfs)->workloadCaptureStatus().mode != WorkloadCaptureMode::procfs ||
            (*explicitProcfs)->workloadCaptureStatus().processIntervalMs != 4000)
            return 1;
    }
    CpuCapture capture;
    auto observe = [&](Milliseconds boot, Milliseconds awake, std::optional<CpuCounters> counters) {
        capture.observe(boot, awake, counters, {}, SamplingInterval{10});
    };
    observe(0ms, 0ms, CpuCounters{10, 10});
    observe(1500ms, 1500ms, CpuCounters{13, 11});
    observe(2500ms, 2500ms, std::nullopt);
    observe(3500ms, 3500ms, CpuCounters{20, 20});
    observe(4500ms, 4500ms, CpuCounters{1, 1});
    observe(5500ms, 5500ms, CpuCounters{1, 2});
    observe(6500ms, 6000ms, CpuCounters{2, 2}); // Partial suspend.
    observe(10s, 9500ms, CpuCounters{3, 3});    // Late observation.
    const auto& history = capture.snapshot().history;
    if (history.summarize(0ms, 10s).covered != 2500ms || history.summarize(0ms, 1500ms).meanBusyFraction != 0.75 ||
        history.summarize(4500ms, 5500ms).meanBusyFraction != 0.0 || history.summarize(5500ms, 10s).meanBusyFraction)
        return 1;
    auto old = capture.snapshot();
    for (int i = 1; i <= 302; ++i) {
        observe(10s + i * 1s, 9500ms + i * 1s, CpuCounters{3u + static_cast<unsigned>(i), 3});
    }
    if (history.summarize(0ms, 312s).covered != 300s || history.summarize(0ms, 12s).covered != 0ms ||
        old.history.summarize(0ms, 10s).covered != 2500ms)
        return 1;
    observe(610500ms, 610000ms, CpuCounters{400, 4});
    if (history.summarize(0ms, 312s).covered != 1500ms)
        return 1;
    observe(930s, 929500ms, CpuCounters{500, 4});
    if (history.summarize(0ms, 930s).covered != 0ms)
        return 1;

    auto recorder = CpuRecorder::start();
    if (!recorder) {
        std::fprintf(stderr, "%s\n", recorder.error().c_str());
        return 1;
    }
    pollfd ready{(*recorder)->notificationFd(), POLLIN, 0};
    CpuSnapshot first, latest;
    if (poll(&ready, 1, 3000) != 1 || !(*recorder)->readLatest(first))
        return 1;
    // Leave the notification unread across several producer ticks.
    std::this_thread::sleep_for(500ms);
    if (poll(&ready, 1, 1000) != 1 || !(*recorder)->readLatest(latest))
        return 1;
    std::size_t count = 0;
    for (const auto segment : latest.history.intervals())
        count += segment.size();
    if (count < 2 || first.history.summarize(0ms, latest.end).covered != 0ms) {
        std::fputs("Slow reader affected independent capture or its own prior snapshot\n", stderr);
        return 1;
    }
    (*recorder)->setSamplingInterval(SamplingInterval{19});
    // A faster setting interrupts the ten-second wait immediately.
    (*recorder)->setSamplingInterval(SamplingInterval{1});
    auto start = latest.end;
    for (int i = 0; i < 3; ++i)
        if (poll(&ready, 1, 1500) != 1 || !(*recorder)->readLatest(latest))
            return 1;
    return latest.end - start > 1200ms;
}
