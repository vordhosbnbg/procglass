#include "app/Desktop.hpp"
#include "collect/windows/Recorder.hpp"
#include "windowsCosts.hpp"
#include "windowsInspect.hpp"

#include <SDL3/SDL.h>
#include <windows.h>

#include <shellapi.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace {
// A separate Win32 desktop exercises the normal Vulkan path without taking focus from the user.
// No desktop switch, system input, real shell registration or saved settings.
class PrivateDesktop {
    HDESK original_ = GetThreadDesktop(GetCurrentThreadId());
    HDESK desktop_{};

  public:
    PrivateDesktop() = default;
    PrivateDesktop(const PrivateDesktop&) = delete;
    PrivateDesktop& operator=(const PrivateDesktop&) = delete;
    bool enter() {
        const auto name = L"ProcGlass.Test." + std::to_wstring(GetCurrentProcessId());
        desktop_ = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        return desktop_ && SetThreadDesktop(desktop_);
    }
    ~PrivateDesktop() {
        if (desktop_) {
            SetThreadDesktop(original_);
            CloseDesktop(desktop_);
        }
    }
};
HWND trayWindow{};
UINT trayMessage{}, trayIcon{};
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
bool simulatedTip{};
#endif
bool notify(DWORD command, NOTIFYICONDATAW& data) {
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    if (command == NIM_MODIFY && std::wstring_view(data.szTip).starts_with(L"Simulated Ada · GPU execution"))
        simulatedTip = true;
#endif
    if (command == NIM_ADD && !trayWindow) {
        trayWindow = data.hWnd;
        trayMessage = data.uCallbackMessage;
        trayIcon = data.uID;
    }
    return true;
}
struct Probe {
    bool scrub{}, reopen{}, quick{}, costs{}, inspect{}, continuous{};
    unsigned shown{}, hidden{}, phase{};
    SDL_WindowID window{};
    int width{}, height{};
    Uint64 start{};
    std::atomic<unsigned> events{};

    Uint64 durationSeconds() const {
        if (costs)
            return 300;
        if (!reopen)
            return 90;
        if (quick)
            return 11;
        return continuous ? 320 : 310;
    }
};
constexpr Uint64 period = SDL_NS_PER_SECOND / 30;
constexpr Uint64 second = SDL_NS_PER_SECOND;

Uint64 advanceReopen(Probe& probe, Uint64 elapsed) {
    // All events are routed to this process. Select a point close to the right edge, then
    // release and recreate the renderer through the tray icon's native notification.
    const Uint64 reopenAt = probe.quick ? (probe.continuous ? 8 : 7) : (probe.continuous ? 312 : 302);
    const Uint64 due[] = {probe.quick ? 3 * second : 24 * second, probe.quick ? 5 * second : 27 * second,
                          reopenAt * second};
    if (probe.phase >= 3)
        return probe.durationSeconds() * second - elapsed;
    if (elapsed < due[probe.phase])
        return due[probe.phase] - elapsed;
    if (probe.phase++ == 0) {
        SDL_Event motion{};
        motion.motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.windowID = probe.window;
        motion.motion.x = probe.width * 0.67f;
        motion.motion.y = probe.height * 0.23f;
        SDL_PushEvent(&motion);
        SDL_Event click{};
        click.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        click.button.windowID = probe.window;
        click.button.button = SDL_BUTTON_LEFT;
        click.button.down = true;
        click.button.x = motion.motion.x;
        click.button.y = motion.motion.y;
        SDL_PushEvent(&click);
        click.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
        click.button.down = false;
        SDL_PushEvent(&click);
    } else if (PostMessageW(trayWindow, trayMessage, 0, MAKELPARAM(WM_LBUTTONUP, trayIcon)))
        ++probe.events;
    return period;
}

Uint64 SDLCALL advance(void* context, SDL_TimerID, Uint64) {
    auto& probe = *static_cast<Probe*>(context);
    auto elapsed = SDL_GetTicksNS() - probe.start;
    // Leave room on both sides of the short fixture's pin for 500 ms scans.
    if (probe.inspect && probe.quick) {
        if (elapsed < 4 * second)
            return 4 * second - elapsed;
        elapsed -= 4 * second;
    }
    SDL_Event event{};
    const auto duration = probe.durationSeconds() * second;
    if (elapsed >= duration) {
        event.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&event);
        if (trayWindow)
            PostMessageW(trayWindow, WM_NULL, 0, 0);
        return 0;
    }
    if (probe.reopen)
        return advanceReopen(probe, elapsed);
    if (!probe.scrub)
        return duration - elapsed;
    // Generate input only inside this process. Leave the system cursor and other windows alone.
    const auto phase = static_cast<float>(elapsed % (4 * SDL_NS_PER_SECOND)) / SDL_NS_PER_SECOND;
    event.motion.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = probe.window;
    event.motion.x = probe.width * (0.25f + 0.21f * std::abs(phase - 2.f));
    event.motion.y = probe.height * 0.23f;
    if (SDL_PushEvent(&event))
        ++probe.events;
    return period;
}

bool SDLCALL observeWindow(void* context, SDL_Event* event) {
    if (!SDL_IsMainThread())
        return true;
    auto& probe = *static_cast<Probe*>(context);
    if (event->type == SDL_EVENT_WINDOW_HIDDEN && event->window.windowID == probe.window)
        ++probe.hidden;
    if (event->type != SDL_EVENT_WINDOW_SHOWN)
        return true;
    ++probe.shown;
    if (probe.window)
        return true;
    const auto window = SDL_GetWindowFromID(event->window.windowID);
    if (!window || !SDL_GetWindowSize(window, &probe.width, &probe.height))
        return true;
    probe.window = event->window.windowID;
    probe.start = SDL_GetTicksNS();
    if ((!probe.costs || probe.scrub) &&
        !SDL_AddTimerNS(probe.scrub || probe.reopen ? period : 90 * second, advance, &probe)) {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        probe.window = 0;
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
#ifdef PROCGLASS_WINDOWS_NVIDIA
    if (argc > 1 && std::string_view(argv[argc - 1]) == "--nvidia") {
        --argc;
        costs::requireNvidia = true;
    }
#endif
    if (argc == 4 && std::string_view(argv[1]) == "--cost") {
        const std::string_view mode = argv[2], cadence = argv[3];
        if (cadence != "100" && cadence != "500")
            return 2;
        const bool fast = cadence == "100";
        if (mode == "sampler")
            return costs::sampler(fast);
        if (mode != "cold" && mode != "hidden" && mode != "visible" && mode != "scrub")
            return 2;
        PrivateDesktop desktop;
        Probe probe{.scrub = mode == "scrub", .costs = true};
        if (!desktop.enter() || !SDL_Init(SDL_INIT_EVENTS) || !SDL_AddEventWatch(observeWindow, &probe))
            return 1;
        const auto measure = [](procglass::windows::Recorder& recorder, std::uint64_t frames, bool visible,
                                bool renderer) {
            DWORD available{};
            if (!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &available, nullptr))
                return false;
            if (!available)
                return true;
            const auto command = std::getchar();
            if (command == 'h')
                return trayWindow && PostMessageW(trayWindow, trayMessage, 0, MAKELPARAM(WM_LBUTTONUP, trayIcon));
            return costs::sample(command, recorder, frames, visible, renderer);
        };
        return procglass::runWindowsDesktopProbe(notify, false,
                                                 {fast, mode == "cold", measure, nullptr, costs::requireNvidia});
    }
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    if (argc == 2 && std::string_view(argv[1]) == "ada-smoke") {
        if (costs::requireNvidia)
            return 2;
        PrivateDesktop desktop;
        Probe probe{.reopen = true, .quick = true, .inspect = true};
        if (!desktop.enter() || !SDL_Init(SDL_INIT_EVENTS) || !SDL_AddEventWatch(observeWindow, &probe))
            return 1;
        const auto result = procglass::runAdaReplay(notify);
        std::printf("events=%u shown=%u hidden=%u simulated_tip=%d\n", probe.events.load(), probe.shown, probe.hidden,
                    simulatedTip);
        return result || !simulatedTip || probe.events != 2 || probe.shown < 2 || !probe.hidden ? 1 : 0;
    }
#endif
    const bool continuous = argc == 11 && std::string_view(argv[1]) == "--tray-bursts";
    const bool inspect = continuous || (argc == 11 && std::string_view(argv[1]) == "--inspect");
    const std::string_view mode = inspect ? argv[2] : argc == 2 ? argv[1] : "";
    const bool quick = mode == "smoke" || mode == "smoke-fast";
    const bool fast = mode == "smoke-fast" || mode == "reopen-fast";
    const bool reopen = mode == "reopen" || mode == "reopen-fast" || quick;
    const bool isolated = reopen || mode == "isolated-visible" || mode == "isolated-scrub";
    if (costs::requireNvidia && !reopen)
        return 2;
    if (inspect && (!reopen || !inspection::setJobs(argv + 3)))
        return 2;
    if (!isolated && mode != "visible" && mode != "scrub") {
        std::fputs("Usage: procglass_windows_scrub_probe "
                   "visible|scrub|isolated-visible|isolated-scrub|smoke|smoke-fast|reopen|reopen-fast\n",
                   stderr);
        return 2;
    }
    PrivateDesktop desktop;
    if (isolated && !desktop.enter()) {
        std::fprintf(stderr, "Could not create private desktop (%lu)\n", GetLastError());
        return 1;
    }
    Probe probe{.scrub = mode == "scrub" || mode == "isolated-scrub",
                .reopen = reopen,
                .quick = quick,
                .inspect = inspect,
                .continuous = continuous};
    if (continuous)
        inspection::startTrayTrial(quick, fast);
    if (!SDL_Init(SDL_INIT_EVENTS) || !SDL_AddEventWatch(observeWindow, &probe))
        return 1;
    const int result = isolated ? procglass::runWindowsDesktopProbe(notify, reopen,
                                                                    {.fast = fast,
                                                                     .sample = continuous ? inspection::issue : nullptr,
                                                                     .inspect = inspect ? inspection::observe : nullptr,
                                                                     .nvidiaCounters = costs::requireNvidia})
                                : procglass::runDesktop(procglass::DesktopSource::workloads, {}, true);
    std::printf("width=%d height=%d events=%u shown=%u hidden=%u\n", probe.width, probe.height, probe.events.load(),
                probe.shown, probe.hidden);
    if (inspect && !inspection::passed)
        return 1;
    if (reopen && (probe.events != 2 || probe.shown < 2 || !probe.hidden))
        return 1;
    return result || !probe.window || (probe.scrub && !probe.events) ? 1 : 0;
}
