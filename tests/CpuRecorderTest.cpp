#include "collect/linux/CpuRecorder.hpp"

#include <chrono>
#include <cstdio>
#include <poll.h>
#include <thread>

using namespace std::chrono_literals;
using namespace procglass;

int main() {
    CpuCapture capture;
    capture.observe(0ms, 0ms, CpuCounters{10, 10});
    capture.observe(1500ms, 1500ms, CpuCounters{13, 11});
    capture.observe(2500ms, 2500ms, std::nullopt);
    capture.observe(3500ms, 3500ms, CpuCounters{20, 20});
    capture.observe(4500ms, 4500ms, CpuCounters{1, 1});
    capture.observe(5500ms, 5500ms, CpuCounters{1, 2});
    capture.observe(6500ms, 6000ms, CpuCounters{2, 2}); // Partial suspend.
    capture.observe(10s, 9500ms, CpuCounters{3, 3});    // Late observation.
    const auto& history = capture.snapshot().history;
    if (history.summarize(0ms, 10s).covered != 2500ms || history.summarize(0ms, 1500ms).meanBusyFraction != 0.75 ||
        history.summarize(4500ms, 5500ms).meanBusyFraction != 0.0 || history.summarize(5500ms, 10s).meanBusyFraction)
        return 1;
    auto old = capture.snapshot();
    for (int i = 1; i <= 302; ++i) {
        capture.observe(10s + i * 1s, 9500ms + i * 1s, CpuCounters{3u + static_cast<unsigned>(i), 3});
    }
    if (history.summarize(0ms, 312s).covered != 300s || history.summarize(0ms, 12s).covered != 0ms ||
        old.history.summarize(0ms, 10s).covered != 2500ms)
        return 1;
    capture.observe(610500ms, 610000ms, CpuCounters{400, 4});
    if (history.summarize(0ms, 312s).covered != 1500ms)
        return 1;
    capture.observe(930s, 929500ms, CpuCounters{500, 4});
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
    std::this_thread::sleep_for(3200ms);
    if (poll(&ready, 1, 1000) != 1 || !(*recorder)->readLatest(latest))
        return 1;
    std::size_t count = 0;
    for (const auto segment : latest.history.intervals())
        count += segment.size();
    if (count < 2 || first.history.summarize(0ms, latest.end).covered != 0ms) {
        std::fputs("Slow reader affected independent capture or its own prior snapshot\n", stderr);
        return 1;
    }
    return 0;
}
