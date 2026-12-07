#include "collect/linux/CpuRecorder.hpp"

#include <cstdio>

// Keep the production worker running without a tray or UI reader. Close stdin to join it.
int main() {
    auto recorder = procglass::CpuRecorder::start();
    if (!recorder) {
        std::fprintf(stderr, "%s\n", recorder.error().c_str());
        return 1;
    }
    std::puts("Ready");
    std::fflush(stdout);
    std::getchar();
    procglass::CpuSnapshot last;
    if (!(*recorder)->readLatest(last))
        return 1;
    std::printf("Captured %lld ms\n", static_cast<long long>(last.end.count()));
    return 0;
}
