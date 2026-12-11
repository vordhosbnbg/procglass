#include "app/Desktop.hpp"

#include <SDL3/SDL.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace {
struct Probe {
    bool scrub{};
    SDL_WindowID window{};
    int width{}, height{};
    Uint64 start{};
    std::atomic<unsigned> events{};
};
constexpr Uint64 period = SDL_NS_PER_SECOND / 30;
constexpr Uint64 duration = 90 * SDL_NS_PER_SECOND;

Uint64 SDLCALL advance(void* context, SDL_TimerID, Uint64) {
    auto& probe = *static_cast<Probe*>(context);
    const auto elapsed = SDL_GetTicksNS() - probe.start;
    SDL_Event event{};
    if (elapsed >= duration) {
        event.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&event);
        return 0;
    }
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
    if (event->type != SDL_EVENT_WINDOW_SHOWN || !SDL_IsMainThread())
        return true;
    auto& probe = *static_cast<Probe*>(context);
    if (probe.window)
        return true;
    const auto window = SDL_GetWindowFromID(event->window.windowID);
    if (!window || !SDL_GetWindowSize(window, &probe.width, &probe.height))
        return true;
    probe.window = event->window.windowID;
    probe.start = SDL_GetTicksNS();
    if (!SDL_AddTimerNS(probe.scrub ? period : duration, advance, &probe)) {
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
    if (mode != "visible" && mode != "scrub") {
        std::fputs("Usage: procglass_windows_scrub_probe visible|scrub\n", stderr);
        return 2;
    }
    Probe probe{.scrub = mode == "scrub"};
    if (!SDL_Init(SDL_INIT_EVENTS) || !SDL_AddEventWatch(observeWindow, &probe))
        return 1;
    const int result = procglass::runDesktop(procglass::DesktopSource::workloads, {}, true);
    std::printf("width=%d height=%d motion_events=%u\n", probe.width, probe.height, probe.events.load());
    return result || !probe.window || (probe.scrub && !probe.events) ? 1 : 0;
}
