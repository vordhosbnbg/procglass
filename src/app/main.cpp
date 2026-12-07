#include "app/Desktop.hpp"
#include "collect/linux/SystemCpu.hpp"
#include "core/CpuHistory.hpp"

#include <SDL3/SDL_version.h>
#include <imgui.h>

#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
using namespace std::chrono_literals;

void printUsage(std::ostream& out) {
    out << "Usage: procglass [--workloads | --tray-replay | --replay | --sample | --version | --help]\n"
           "  With no arguments, record live CPU history in the system tray.\n"
           "  --workloads    Also retain process and service observations every four seconds\n"
           "  --tray-replay  Show the Plasma tray and window with deterministic hardware activity\n"
           "  --replay   Summarize four seconds of synthetic CPU history\n"
           "  --sample   Measure system CPU usage over one second on Linux\n";
}

int replayHistory() {
    constexpr std::array<procglass::CpuInterval, 3> samples{{
        {0ms, 1000ms, 0.25},
        {1000ms, 2000ms, 1.0},
        {3000ms, 4000ms, 0.25},
    }};
    procglass::CpuHistory history(samples.size());
    for (const auto& interval : samples) {
        if (!history.append(interval)) {
            std::cerr << "Invalid CPU replay fixture\n";
            return 1;
        }
    }
    const auto summary = history.summarize(0ms, samples.back().end);
    std::cout << "Replay CPU mean " << std::fixed << std::setprecision(1) << 100 * summary.meanBusyFraction.value()
              << "%, coverage " << summary.covered.count() << " / " << samples.back().end.count() << " ms\n";
    return 0;
}

int sampleCpu() {
    const auto before = procglass::readSystemCpu();
    if (!before) {
        std::cerr << before.error() << '\n';
        return 1;
    }
    std::this_thread::sleep_for(1s);
    const auto after = procglass::readSystemCpu();
    if (!after) {
        std::cerr << after.error() << '\n';
        return 1;
    }
    const auto busy = procglass::cpuBusyFraction(*before, *after);
    if (!busy) {
        std::cerr << "No comparable CPU counter interval\n";
        return 1;
    }
    std::cout << "System CPU " << std::fixed << std::setprecision(1) << 100 * *busy << "%\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 1)
        return procglass::runDesktop(procglass::DesktopSource::live);
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        printUsage(std::cout);
        return 0;
    }
    if (argc == 2) {
        const std::string_view command(argv[1]);
        if (command == "--workloads")
            return procglass::runDesktop(procglass::DesktopSource::workloads);
        if (command == "--tray-replay") {
            return procglass::runDesktop(procglass::DesktopSource::replay);
        }
        if (command == "--replay") {
            return replayHistory();
        }
        if (command == "--sample") {
            return sampleCpu();
        }
        if (command == "--version") {
            const int sdl = SDL_GetVersion();
            std::cout << "ProcGlass " << PROCGLASS_VERSION << " (SDL " << SDL_VERSIONNUM_MAJOR(sdl) << '.'
                      << SDL_VERSIONNUM_MINOR(sdl) << '.' << SDL_VERSIONNUM_MICRO(sdl) << ", Dear ImGui "
                      << ImGui::GetVersion() << ")\n";
            return 0;
        }
    }
    printUsage(std::cerr);
    return 2;
}
