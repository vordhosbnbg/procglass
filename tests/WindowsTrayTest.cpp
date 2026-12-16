#include "app/WindowsTray.hpp"
#include "AllocationCounter.hpp"
#include "WindowsViews.hpp"
#include "collect/windows/NativeHandle.hpp"

#include "collect/windows/Recorder.hpp"
#include "core/HardwareSummary.hpp"

#include <SDL3/SDL.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace {
using namespace procglass;
using namespace std::chrono_literals;
void drain(WindowsTray& tray) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        DispatchMessageW(&message);
    SDL_Event event{};
    while (SDL_PollEvent(&event))
        (void)tray.handleEvent(event);
}
bool checkSession() {
    // Keep both the mutex and the hidden activation window private to this test.
    const auto name = L"ProcGlass.Test." + std::to_wstring(GetCurrentProcessId());
    unsigned opens{};
    const auto countOpen = [](void* data, TrayAction action) {
        if (action == TrayAction::open)
            ++*static_cast<unsigned*>(data);
    };
    {
        WindowsTray primary(countOpen, &opens);
        if (primary.claimInstance(name) != DesktopInstance::primary)
            return false;
        // No configured icons. Activation must work even without Explorer.
        if (primary.start())
            return false;
        WindowsTray other(countOpen, &opens);
        if (other.claimInstance(name + L".Replay") != DesktopInstance::primary)
            return false;
        for (unsigned i = 1; i <= 2; ++i) {
            WindowsTray second(countOpen, &opens);
            if (second.claimInstance(name) != DesktopInstance::activated)
                return false;
            drain(primary);
            if (opens != i)
                return false;
        }
    }
    WindowsTray successor(countOpen, &opens);
    return successor.claimInstance(name) == DesktopInstance::primary;
}
struct Shell {
    HWND window{};
    UINT callback{}, id{};
    unsigned adds{}, versions{}, toggles{}, losses{}, quits{};
    bool running{true}, registered{};
    bool notify(DWORD command, NOTIFYICONDATAW& data) {
        if (!running)
            return false;
        switch (command) {
        case NIM_ADD:
            ++adds;
            if (registered || !data.hIcon || !data.hWnd)
                return false;
            window = data.hWnd;
            callback = data.uCallbackMessage;
            id = data.uID;
            registered = true;
            return true;
        case NIM_MODIFY:
            return registered && data.uID == id;
        case NIM_SETVERSION:
            ++versions;
            return registered && data.uVersion == NOTIFYICON_VERSION_4;
        case NIM_DELETE:
            registered = false;
            return true;
        default:
            return false;
        }
    }
};
bool warmedTray() {
    static bool cycleTip{};
    cycleTip = false;
    WindowsTray tray([](void*, TrayAction) {}, nullptr,
                     [](DWORD command, NOTIFYICONDATAW& data) {
                         if (command == NIM_MODIFY) {
                             const std::wstring_view tip{data.szTip};
                             cycleTip |= tip.contains(L"By cycles") && tip.contains(L"worker.exe");
                         }
                         return true;
                     });
    test::WindowsViews samples;
    tray.configure({}, samples.devices, 0);
    if (!tray.start() || !tray.needsHardware())
        return false;
    allocations = 0;
    for (unsigned i = 0; i < 120; ++i) {
        if (!samples.advance(i >= 80 && i % 2 == 0))
            return false;
        counting = i >= 80;
        tray.refreshTooltips(samples.cpu, samples.hardware, samples.end, &samples.work, 3);
        tray.update(samples.cpu, samples.hardware, samples.end);
        counting = false;
    }
    if (allocations)
        std::fprintf(stderr, "40 warmed tray updates allocated %u C++ buffers\n", allocations);
    return !allocations && cycleTip;
}

bool profiledTray() {
    static std::wstring tip;
    tip.clear();
    WindowsTray tray([](void*, TrayAction) {}, nullptr,
                     [](DWORD command, NOTIFYICONDATAW& data) {
                         if (command == NIM_MODIFY)
                             tip = data.szTip;
                         return true;
                     });
    test::WindowsViews samples;
    DesktopPreferences preferences;
    preferences.graphs.rows.emplace().push_back({Resource::gpu, {}});
    tray.configure(preferences, samples.devices, 0);
    if (!tray.start())
        return false;
    for (unsigned i = 0; i < 10; ++i)
        if (!samples.advance())
            return false;
    const std::array counters{GpuCounterInterval{900ms, 1s, .75, .50}};
    samples.hardware.observeGpuCounters(0, counters);
    const auto update = [&] {
        tray.refreshTooltips(samples.cpu, samples.hardware, samples.end, &samples.work, 3);
        tray.update(samples.cpu, samples.hardware, samples.end);
    };
    update();
    if (!tip.starts_with(L"GPU execution 75") || !tip.contains(L"Busiest engine 0.00-1.00s") ||
        !tip.contains(L"worker.exe") || !tip.contains(L"25"))
        return false;
    samples.hardware.observeGpuCounters(GpuPercentages::capacity, {});
    update();
    return tip.starts_with(L"GPU 25") && tip.contains(L"Busiest engine") && !tip.contains(L"execution");
}

bool checkRecovery() {
    // Exercise the real hidden window, message routing and SDL queue without affecting Explorer.
    static Shell shell;
    WindowsTray tray(
        [](void*, TrayAction action) {
            shell.toggles += action == TrayAction::toggleWindow;
            shell.losses += action == TrayAction::hostLost;
            shell.quits += action == TrayAction::quit;
        },
        nullptr, [](DWORD command, NOTIFYICONDATAW& data) { return shell.notify(command, data); });
    DesktopPreferences preferences;
    preferences.graphs.rows.emplace().push_back({Resource::cpu, {}});
    tray.configure(preferences, {}, missingDevice);
    if (!tray.start() || shell.versions != 1)
        return false;
    if (!SendMessageW(shell.window, WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP))
        return false;
    SendMessageW(shell.window, WM_ENDSESSION, FALSE, ENDSESSION_CLOSEAPP);
    drain(tray);
    if (shell.quits)
        return false;
    SendMessageW(shell.window, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP);
    drain(tray);
    if (shell.quits != 1)
        return false;
    const auto created = RegisterWindowMessageW(L"TaskbarCreated");
    if (!created)
        return false;
    SendMessageW(shell.window, shell.callback, 0, MAKELPARAM(WM_LBUTTONUP, shell.id));
    SendMessageW(shell.window, shell.callback, 0, MAKELPARAM(NIN_KEYSELECT, shell.id));
    SendMessageW(shell.window, shell.callback, 0, MAKELPARAM(WM_LBUTTONUP, shell.id + 1));
    SendMessageW(shell.window, created, 0, 0); // The existing icon survived.
    drain(tray);
    if (!tray.available() || shell.toggles != 2 || shell.adds != 2 || shell.versions != 2 || shell.losses)
        return false;

    CpuHistory cpu(4);
    HardwareHistory hardware(4);
    shell.running = shell.registered = false;
    tray.update(cpu, hardware, 1s);
    tray.update(cpu, hardware, 2s);
    drain(tray);
    if (tray.available() || shell.losses)
        return false;
    shell.running = true;
    SendMessageW(shell.window, created, 0, 0);
    tray.update(cpu, hardware, 7s);
    drain(tray);
    if (!tray.available() || shell.versions != 3 || shell.losses)
        return false;

    shell.running = shell.registered = false;
    SendMessageW(shell.window, created, 0, 0);
    tray.update(cpu, hardware, 12s);
    tray.update(cpu, hardware, 18s);
    drain(tray);
    if (tray.available() || shell.losses != 1)
        return false;
    shell.running = true;
    tray.update(cpu, hardware, 24s); // Fallback retry even without a new broadcast.
    if (!tray.available() || shell.versions != 4)
        return false;
    shell.running = shell.registered = false;
    SendMessageW(shell.window, created, 0, 0);
    tray.update(cpu, hardware, 29s);
    shell.running = true;
    SendMessageW(shell.window, created, 0, 0);
    drain(tray); // Ignore a pending hostLost action when the shell has already recovered.
    if (!tray.available() || shell.losses != 1)
        return false;
    tray.stop();
    return !shell.registered;
}

// Exercise the real activation path, tooltip reads and full publications without opening a
// renderer, touching preferences or registering icons in the user's shell.
bool checkHistory(bool fast) {
    auto started = windows::Recorder::start(true, {}, {}, fast);
    if (!started)
        return false;
    auto& recorder = **started;
    const auto name = L"ProcGlass.Test.History." + std::to_wstring(GetCurrentProcessId());
    unsigned opens{};
    const auto opened = [](void* data, TrayAction action) {
        if (action == TrayAction::open)
            ++*static_cast<unsigned*>(data);
    };
    WindowsTray tray(opened, &opens, [](DWORD, NOTIFYICONDATAW&) { return true; });
    if (tray.claimInstance(name) != DesktopInstance::primary)
        return false;
    DesktopPreferences preferences;
    tray.configure(preferences, recorder.devices(), missingDevice);
    if (!tray.start() || !tray.needsHardware())
        return false;

    CpuSnapshot hidden, visible;
    WorkloadHistory work(windows::Recorder::processFrames(fast));
    const auto until = [&](Milliseconds target) {
        while (hidden.end < target) {
            if (WaitForSingleObject(recorder.notification(), 3000) != WAIT_OBJECT_0 ||
                !recorder.readLatest(hidden, false, nullptr, tray.needsHardware()))
                return false;
            if (tray.tooltipsDue(hidden.end, false)) {
                struct Refresh {
                    WindowsTray& tray;
                    const CpuSnapshot& snapshot;
                } context{tray, hidden};
                recorder.inspectWorkloads(&context, [](void* data, const WorkloadHistory& history) {
                    auto& [icons, snapshot] = *static_cast<Refresh*>(data);
                    icons.refreshTooltips(snapshot.history, snapshot.hardware, snapshot.end, &history, 3);
                });
            }
            tray.update(hidden.history, hidden.hardware, hidden.end);
            drain(tray);
        }
        return true;
    };
    const auto reopen = [&] {
        const auto previous = opens;
        WindowsTray second(opened, &opens);
        if (second.claimInstance(name) != DesktopInstance::activated)
            return false;
        drain(tray);
        return opens == previous + 1 && recorder.readLatest(visible, true, &work) && work.hasWindowsProcesses();
    };
    if (!until(8s) || !reopen())
        return false;
    // A process scan can finish after the last hardware timestamp, even on a shared wake.
    const auto at = std::min(work.frame(work.frameCount() - 1).end, visible.end) - 1ms;
    const auto* frame = work.at(at);
    if (!frame || frame->samples.empty())
        return false;
    const auto id = frame->id;
    const auto cpu = visible.history.summarize(at - 1s, at);
    if (!cpu.meanBusyFraction || !until(90s))
        return false;
    GraphLayout withoutRam;
    withoutRam.rows.emplace();
    for (const auto resource : defaultGraphOrder)
        if (resource != Resource::memory)
            withoutRam.rows->push_back({resource, {}});
    recorder.setGraphLayout(withoutRam);
    if (!until(95s))
        return false;
    recorder.setGraphLayout({});
    if (!until(302s) || !reopen())
        return false;
    const auto* original = work.at(at);
    const auto again = visible.history.summarize(at - 1s, at);
    if (!original || original->id != id || again.meanBusyFraction != cpu.meanBusyFraction ||
        again.covered != cpu.covered)
        return false;
    const auto begin = visible.end - CpuSnapshot::retention;
    const auto ram = summarizeHardware(visible.hardware, Metric::usedRam, begin, visible.end);
    const auto gap = summarizeHardware(visible.hardware, Metric::usedRam, 91s, 94s);
    const auto coverage = visible.history.summarize(begin, visible.end).covered;
    for (const auto metric :
         {Metric::cpuStall, Metric::memoryStall, Metric::ioStall, Metric::cpuTemperature, Metric::diskTemperature})
        if (summarizeHardware(visible.hardware, metric, begin, visible.end).covered != 0ms)
            return false;
    unsigned partial{};
    for (std::size_t i = 0; i < work.frameCount(); ++i)
        partial += work.frame(i).coverage.missedProcesses != 0;
    std::printf("period_ms=%lld cpu_ms=%lld ram_ms=%lld gap_covered_ms=%lld frames=%zu partial=%u\n",
                static_cast<long long>(windows::Recorder::processPeriod(fast).count()),
                static_cast<long long>(coverage.count()), static_cast<long long>(ram.covered.count()),
                static_cast<long long>(gap.covered.count()), work.frameCount(), partial);
    // Keep an owned publication while the underlying ring evicts the original interval.
    if (!until(312s) || original->id != id || !reopen())
        return false;
    return gap.covered == 0ms && ram.covered > 0ms && ram.covered < CpuSnapshot::retention && coverage > 0ms &&
           !work.at(at) && !visible.history.summarize(at - 1s, at).covered.count();
}

bool checkExplorer() {
    // Opt in on an interactive desktop. Remove only this fixture's own icon and
    // deliver the recreation message only to its window, never to other apps.
    static NOTIFYICONDATAW icon{};
    static unsigned registrations{}, removals{};
    WindowsTray tray([](void*, TrayAction) {}, nullptr,
                     [](DWORD command, NOTIFYICONDATAW& data) {
                         if (!Shell_NotifyIconW(command, &data))
                             return false;
                         if (command == NIM_ADD) {
                             icon = data;
                             ++registrations;
                         } else if (command == NIM_DELETE)
                             ++removals;
                         return true;
                     });
    const auto created = RegisterWindowMessageW(L"TaskbarCreated");
    DesktopPreferences preferences;
    preferences.graphs.rows.emplace().push_back({Resource::cpu, {}});
    tray.configure(preferences, {}, missingDevice);
    if (!created || !tray.start() || registrations != 1 || !icon.hWnd || !Shell_NotifyIconW(NIM_DELETE, &icon))
        return false;
    SendMessageW(icon.hWnd, created, 0, 0);
    if (!tray.available() || registrations != 2 || !Shell_NotifyIconW(NIM_MODIFY, &icon))
        return false;
    SendMessageW(icon.hWnd, created, 0, 0);
    if (!tray.available() || !Shell_NotifyIconW(NIM_MODIFY, &icon))
        return false;
    tray.stop();
    return removals == 1;
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    const bool explorer = mode == "--shell";
    const bool history = mode == "--history" || mode == "--history-100ms";
    if (argc != 1 && !explorer && !history) {
        std::fputs("Usage: procglass_windows_tray_test [--shell|--history|--history-100ms]\n", stderr);
        return 2;
    }
    if (!SDL_Init(SDL_INIT_EVENTS))
        return 1;
    const bool passed = history    ? checkHistory(mode == "--history-100ms")
                        : explorer ? checkExplorer()
                                   : checkSession() && checkRecovery() && warmedTray() && profiledTray();
    SDL_Quit();
    return passed ? 0 : 1;
}
