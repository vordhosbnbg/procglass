#include "app/Desktop.hpp"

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
bool notify(DWORD command, NOTIFYICONDATAW& data) {
    if (command == NIM_ADD && !trayWindow) {
        trayWindow = data.hWnd;
        trayMessage = data.uCallbackMessage;
        trayIcon = data.uID;
    }
    return true;
}
struct Probe {
    bool scrub{}, reopen{}, quick{};
    unsigned shown{}, hidden{}, phase{};
    SDL_WindowID window{};
    int width{}, height{};
    Uint64 start{};
    std::atomic<unsigned> events{};
};
constexpr Uint64 period = SDL_NS_PER_SECOND / 30;
constexpr Uint64 second = SDL_NS_PER_SECOND;

Uint64 advanceReopen(Probe& probe, Uint64 elapsed) {
    // All events are routed to this process. Select a point close to the right edge, then
    // release and recreate the renderer through the tray icon's native notification.
    const Uint64 due[] = {probe.quick ? 3 * second : 24 * second, probe.quick ? 5 * second : 27 * second,
                          probe.quick ? 7 * second : 302 * second};
    if (probe.phase >= 3)
        return (probe.quick ? 11 : 310) * second - elapsed;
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
    const auto elapsed = SDL_GetTicksNS() - probe.start;
    SDL_Event event{};
    const auto duration = (probe.reopen ? (probe.quick ? 11 : 310) : 90) * second;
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
    if (!SDL_AddTimerNS(probe.scrub || probe.reopen ? period : 90 * second, advance, &probe)) {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        probe.window = 0;
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    const bool reopen = mode == "reopen" || mode == "smoke";
    const bool isolated = reopen || mode == "isolated-visible" || mode == "isolated-scrub";
    if (!isolated && mode != "visible" && mode != "scrub") {
        std::fputs("Usage: procglass_windows_scrub_probe visible|scrub|isolated-visible|isolated-scrub|smoke|reopen\n",
                   stderr);
        return 2;
    }
    PrivateDesktop desktop;
    if (isolated && !desktop.enter()) {
        std::fprintf(stderr, "Could not create private desktop (%lu)\n", GetLastError());
        return 1;
    }
    Probe probe{.scrub = mode == "scrub" || mode == "isolated-scrub", .reopen = reopen, .quick = mode == "smoke"};
    if (!SDL_Init(SDL_INIT_EVENTS) || !SDL_AddEventWatch(observeWindow, &probe))
        return 1;
    const int result = isolated ? procglass::runWindowsDesktopProbe(notify, reopen)
                                : procglass::runDesktop(procglass::DesktopSource::workloads, {}, true);
    std::printf("width=%d height=%d events=%u shown=%u hidden=%u\n", probe.width, probe.height, probe.events.load(),
                probe.shown, probe.hidden);
    if (reopen && (probe.events != 2 || probe.shown < 2 || !probe.hidden))
        return 1;
    return result || !probe.window || (probe.scrub && !probe.events) ? 1 : 0;
}
