#include "app/Desktop.hpp"
#include "collect/linux/CollectorProtocol.hpp"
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
    out << "Usage: procglass [OPTION [SOCKET]]\n"
           "  By default, use 100 ms BPF workload capture or four-second procfs sampling.\n"
           "  --no-workloads   Record hardware history only\n"
           "  --workloads   Use four-second procfs workload sampling\n"
           "  --workloads-procfs-100ms   Use procfs workload scans every 100 ms\n"
           "  --workloads-procfs-cpu-100ms   Use 100 ms procfs CPU scans and 1 s metadata\n"
           "  --workloads-bpf [SOCKET]   Request BPF CPU, membership and RSS every 100 ms with procfs fallback\n"
           "  --workloads-bpf-strict [SOCKET]   Request CPU-only BPF snapshots without procfs fallback\n"
           "  --workloads-bpf-events [SOCKET]   Request experimental scheduler event accounting\n"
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
        return procglass::runDesktop(procglass::DesktopSource::workloads,
                                     {.fast = true,
                                      .collectorSocket = procglass::collector::systemSocket,
                                      .kernelMembership = true,
                                      .kernelResident = true,
                                      .alternateCollectorSocket = procglass::collector::developmentSocket});
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        printUsage(std::cout);
        return 0;
    }
    const std::string_view command(argv[1]);
    const bool events = command == "--workloads-bpf-events";
    if ((argc == 2 || argc == 3) && (events || command == "--workloads-bpf" || command == "--workloads-bpf-strict")) {
        const std::string_view path =
            argc == 3 ? argv[2] : (events ? procglass::collector::schedulerSocket : procglass::collector::systemSocket);
        if (path.empty()) {
            printUsage(std::cerr);
            return 2;
        }
        const bool interactive = command == "--workloads-bpf";
        return procglass::runDesktop(procglass::DesktopSource::workloads, {.fast = true,
                                                                           .collectorSocket = path,
                                                                           .fallback = interactive,
                                                                           .kernelMembership = interactive || events,
                                                                           .kernelResident = interactive,
                                                                           .schedulerEvents = events});
    }
    if (argc == 2) {
        if (command == "--no-workloads")
            return procglass::runDesktop(procglass::DesktopSource::live);
        if (command == "--workloads")
            return procglass::runDesktop(procglass::DesktopSource::workloads);
        if (command == "--workloads-procfs-100ms")
            return procglass::runDesktop(procglass::DesktopSource::workloads, {.fast = true, .collectorSocket = {}});
        if (command == "--workloads-procfs-cpu-100ms")
            return procglass::runDesktop(procglass::DesktopSource::workloads,
                                         {.fast = true, .collectorSocket = {}, .cpuOnly = true});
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
