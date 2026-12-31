#include "app/Desktop.hpp"
#ifdef _WIN32
#include "collect/windows/CpuSampler.hpp"
#ifdef PROCGLASS_WINDOWS_GENERATED
#include "app/NvidiaStatus.hpp"
#include "collect/windows/Recorder.hpp"
#ifdef PROCGLASS_WINDOWS_SAMPLER
#include "collect/windows/NvidiaSampler.hpp"
#include "collect/windows/NvidiaTask.hpp"
#endif
#endif
#else
#include "collect/linux/CollectorProtocol.hpp"
#include "collect/linux/SystemCpu.hpp"
#endif
#include "core/CpuHistory.hpp"

#include <SDL3/SDL_version.h>
#ifdef PROCGLASS_WINDOWS_GUI
#include <SDL3/SDL_main.h>
#endif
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
    out << "Usage: procglass [--show-window] [OPTION]\n"
#ifdef _WIN32
           "  By default, record system hardware and sample process CPU and RAM every 500 ms.\n"
#ifdef PROCGLASS_WINDOWS_GENERATED
           "  --check-nvidia   Check Ampere layouts without reserving counters\n"
           "  --sample-nvidia   Try 100 ms counters on one compatible GPU without saving settings\n"
#ifdef PROCGLASS_WINDOWS_SAMPLER
           "  --sample-nvidia-elevated   Request a temporary sampler through UAC if access is denied\n"
           "  --sample-nvidia-scheduled   Test the installed on-demand sampler without requesting elevation\n"
           "  --nvidia-task-status        Check the installed sampler registration\n"
           "  --install-nvidia-task       Register the installed sampler for this account (UAC)\n"
           "  --remove-nvidia-task        Remove this account's sampler registration (UAC)\n"
#endif
#endif
           "  --no-workloads   Record hardware history only\n"
           "  --workloads   Record hardware and process history\n"
           "  --workloads-100ms   Sample Windows processes every 100 ms at higher CPU and memory cost\n"
#else
           "  By default, use 100 ms BPF workload capture or four-second procfs sampling.\n"
           "  --no-workloads   Record hardware history only\n"
           "  --workloads   Use four-second procfs workload sampling\n"
           "  --workloads-procfs-100ms   Use procfs workload scans every 100 ms\n"
           "  --workloads-procfs-cpu-100ms   Use 100 ms procfs CPU scans and 1 s metadata\n"
           "  --workloads-bpf [SOCKET]   Request BPF CPU, membership, RSS and swap every 100 ms with procfs fallback\n"
           "  --workloads-bpf-strict [SOCKET]   Request CPU-only BPF snapshots without procfs fallback\n"
           "  --workloads-bpf-events [SOCKET]   Request experimental scheduler event accounting\n"
#endif
           "  --show-window  Open the timeline at startup\n"
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
           "  --ada-replay   Open a simulated Ada timeline in a separate session\n"
#endif
           "  --tray-replay  Show deterministic hardware activity in the tray and timeline\n"
           "  --replay   Summarize four seconds of synthetic CPU history\n"
           "  --sample   Measure system CPU usage over one second\n";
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

#ifdef PROCGLASS_WINDOWS_GENERATED
// Use the desktop recorder with no settings path. The package check never
// reserves the profiler. Only an explicit sample request can start a session.
int checkNvidia(bool sample, bool allowElevation = false, bool scheduled = false) {
    using namespace procglass;
    auto owner = windows::Recorder::start(false);
    if (!owner) {
        std::cerr << owner.error() << '\n';
        return 1;
    }
    auto& recorder = **owner;
    const auto compatible = recorder.compatibleNvidiaAdapters();
    std::cout << "NVIDIA Ampere compatible layouts " << compatible.count() << '\n';
    const auto& gpus = recorder.devices().gpus;
    size_t selected{};
    for (size_t i = 0; i < gpus.size() && i < compatible.size(); ++i)
        if (compatible.test(i)) {
            std::cout << gpus[i].label << '\n';
            selected = i;
        }
    if (!sample)
        return 0;
    if (compatible.count() != 1) {
        std::cout << "Standard readings. Sampling requires exactly one compatible adapter.\n";
        return 2;
    }
    recorder.setGraphLayout(GraphLayout{std::vector<GraphSpec>{{Resource::gpu, gpus[selected].id}}});
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (scheduled) {
        recorder.discoverNvidiaTask();
        if (recorder.workloadCaptureStatus().nvidiaTask != windows::NvidiaTask::ready) {
            std::cout << "Scheduled sampler unavailable.\n";
            return 2;
        }
    }
#endif
    recorder.setNvidiaCounters(true, allowElevation);
    CpuSnapshot snapshot;
    auto deadline = std::chrono::steady_clock::now() + (scheduled ? 10s : 3s);
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(50ms);
        if (!recorder.readLatest(snapshot))
            return 1;
        const auto& history = snapshot.hardware;
        const auto execution = history.liveCounter(Metric::gpuExecution, selected, snapshot.end);
        const auto bandwidth = history.liveCounter(Metric::gpuBandwidth, selected, snapshot.end);
        if (execution >= 0 && bandwidth >= 0) {
#ifdef PROCGLASS_WINDOWS_SAMPLER
            if (scheduled)
                std::cout << (recorder.workloadCaptureStatus().nvidiaScheduled ? "Scheduled sampler. "
                                                                               : "Ordinary access. ");
#endif
            std::cout << "Active at 100 ms. Execution " << execution * 100 << "%, DRAM bandwidth " << bandwidth * 100
                      << "%\n";
            return 0;
        }
        const auto status = recorder.workloadCaptureStatus();
#ifdef PROCGLASS_WINDOWS_SAMPLER
        if (allowElevation && status.nvidiaHelper) {
            std::cout << "Requesting administrator approval for the sampler.\n" << std::flush;
            allowElevation = false;
            deadline = std::chrono::steady_clock::now() + 60s;
        }
#endif
        const auto issue = status.nvidiaIssue;
        if (issue != windows::NvidiaIssue::none) {
            std::cout << "Standard readings. " << nvidiaStatusText(issue) << ".\n";
            if (issue == windows::NvidiaIssue::accessDenied)
                std::cout << nvidiaAccessHelp << '\n';
            return 2;
        }
    }
    std::cout << "Standard readings. No complete interval before timeout.\n";
    return 2;
}
#endif

int sampleCpu() {
#ifdef _WIN32
    procglass::windows::CpuSampler sampler;
    procglass::CpuCounters first{}, last{};
    if (!sampler.read(first)) {
        std::cerr << "System CPU counters unavailable\n";
        return 1;
    }
    std::this_thread::sleep_for(1s);
    if (!sampler.read(last)) {
        std::cerr << "System CPU counters unavailable or changed\n";
        return 1;
    }
    const auto busy = procglass::cpuBusyFraction(first, last);
#else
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
#endif
    if (!busy) {
        std::cerr << "No comparable CPU counter interval\n";
        return 1;
    }
    std::cout << "System CPU " << std::fixed << std::setprecision(1) << 100 * *busy << "%\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) {
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (argc > 1) {
        using namespace procglass::windows;
        const std::string_view command(argv[1]);
        if (argc == 3 && (command == "--register-nvidia-task" || command == "--unregister-nvidia-task")) {
            if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
                return 2;
            return detail::task::apply(
                command == "--register-nvidia-task" ? NvidiaTaskAction::install : NvidiaTaskAction::remove, argv[2]);
        }
        if (argc == 2 && command == "--cleanup-nvidia-tasks") {
            if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
                return 2;
            return detail::task::uninstall();
        }
        if (argc == 2 && command == "--nvidia-task-status") {
            const auto state = detail::task::inspect();
            std::cout << "NVIDIA sampler task: "
                      << (state == NvidiaTask::ready     ? "ready"
                          : state == NvidiaTask::missing ? "not registered"
                          : state == NvidiaTask::invalid ? "registration invalid"
                                                         : "unavailable")
                      << '\n';
            return state == NvidiaTask::ready ? 0 : 2;
        }
        if (argc == 2 && (command == "--install-nvidia-task" || command == "--remove-nvidia-task")) {
            const auto result = detail::task::configure(command == "--install-nvidia-task" ? NvidiaTaskAction::install
                                                                                           : NvidiaTaskAction::remove);
            if (result != NvidiaTaskResult::none)
                std::cerr
                    << (result == NvidiaTaskResult::cancelled
                            ? "Cancelled.\n"
                            : "Task setup failed. Use the Program Files installation with an administrator account.\n");
            return result == NvidiaTaskResult::none ? 0 : 2;
        }
    }
    if (argc > 1 && std::string_view(argv[1]) == "--nvidia-sampler") {
        using namespace procglass::windows::detail;
        if (argc != 4 || !SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32) || !sampler::isElevated())
            return 2;
        try {
            return sampler::serve(argv[2], argv[3], runNvidiaSession);
        } catch (const std::exception&) {
            return 1;
        }
    }
#endif
    const bool showWindow = argc > 1 && std::string_view(argv[1]) == "--show-window";
    if (showWindow) {
        --argc;
        ++argv;
    }
    const auto desktop = [showWindow](procglass::DesktopSource source, procglass::WorkloadOptions options = {}) {
        return procglass::runDesktop(source, options, showWindow);
    };
    if (argc == 1)
#ifdef _WIN32
        return desktop(procglass::DesktopSource::workloads);
#else
        return desktop(procglass::DesktopSource::workloads,
                       {.fast = true,
                        .collectorSocket = procglass::collector::systemSocket,
                        .kernelMembership = true,
                        .kernelResident = true,
                        .kernelDeviceIo = true,
                        .kernelGpu = true,
                        .alternateCollectorSocket = procglass::collector::developmentSocket});
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        printUsage(std::cout);
        return 0;
    }
    const std::string_view command(argv[1]);
#ifndef _WIN32
    const bool events = command == "--workloads-bpf-events";
    if ((argc == 2 || argc == 3) && (events || command == "--workloads-bpf" || command == "--workloads-bpf-strict")) {
        const std::string_view path =
            argc == 3 ? argv[2] : (events ? procglass::collector::schedulerSocket : procglass::collector::systemSocket);
        if (path.empty()) {
            printUsage(std::cerr);
            return 2;
        }
        const bool interactive = command == "--workloads-bpf";
        return desktop(procglass::DesktopSource::workloads, {.fast = true,
                                                             .collectorSocket = path,
                                                             .fallback = interactive,
                                                             .kernelMembership = interactive || events,
                                                             .kernelResident = interactive,
                                                             .kernelDeviceIo = interactive,
                                                             .kernelGpu = interactive,
                                                             .schedulerEvents = events});
    }
#endif
    if (argc == 2) {
        if (command == "--no-workloads")
            return desktop(procglass::DesktopSource::live);
        if (command == "--workloads")
            return desktop(procglass::DesktopSource::workloads);
#ifdef _WIN32
        if (command == "--workloads-100ms")
            return desktop(procglass::DesktopSource::workloads, {.fast = true, .collectorSocket = {}});
#else
        if (command == "--workloads-procfs-100ms")
            return desktop(procglass::DesktopSource::workloads, {.fast = true, .collectorSocket = {}});
        if (command == "--workloads-procfs-cpu-100ms")
            return desktop(procglass::DesktopSource::workloads, {.fast = true, .collectorSocket = {}, .cpuOnly = true});
#endif
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (command == "--ada-replay")
            return procglass::runAdaReplay();
#endif
        if (command == "--tray-replay") {
            return desktop(procglass::DesktopSource::replay);
        }
        if (command == "--replay") {
            return replayHistory();
        }
#ifdef PROCGLASS_WINDOWS_GENERATED
#ifdef PROCGLASS_WINDOWS_SAMPLER
        if (command == "--sample-nvidia-scheduled")
            return checkNvidia(true, false, true);
        if (command == "--sample-nvidia-elevated")
            return checkNvidia(true, true);
#endif
        if (command == "--check-nvidia" || command == "--sample-nvidia")
            return checkNvidia(command == "--sample-nvidia");
#endif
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
