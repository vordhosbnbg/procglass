#include "collect/linux/CgroupScan.hpp"
#include "collect/linux/HardwareSampler.hpp"

#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
    using namespace procglass;
    using namespace std::chrono_literals;
    if (argc != 2)
        return 2;
    const std::string_view mode = argv[1];
    if (mode != "process" && mode != "cgroup")
        return 2;
    // Keep the cadence, selected disk and observations identical across independent runs.
    const auto disk = HardwareSampler{}.read().disk;
    const auto device = disk ? std::optional(disk->identity) : std::nullopt;
    ProcessScan processes;
    CgroupScan groups;
    auto next = std::chrono::steady_clock::now();
    for (int tick = 0; tick < 10; ++tick) {
        std::this_thread::sleep_until(next);
        next += 1s;
        const auto start = std::chrono::steady_clock::now();
        if (!(mode == "process" ? processes.sample() : groups.sample(device)))
            return 1;
        const auto us =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
        auto coverage = mode == "process" ? processes.coverage() : groups.coverage();
        auto rows = mode == "process" ? processes.processes().size() : groups.groups().size();
        std::printf("%d %zu %ld %u %u %u\n", tick, rows, us, coverage.missed, coverage.overflow, coverage.missingIo);
        std::fflush(stdout);
    }
}
