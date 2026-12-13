#include <SDL3/SDL.h>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {
int workers() {
    int count = 0;
    for (const auto& task : std::filesystem::directory_iterator("/proc/self/task")) {
        std::string name;
        if (std::getline(std::ifstream(task.path() / "comm"), name) && name == "wl_cursor_surfa")
            ++count;
    }
    return count;
}

bool waitForWorkers(int expected) {
    // The thread can return from creation before it has set its Linux name.
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        if (workers() == expected)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

bool waitForFocus(SDL_Window* window, bool expected) {
    for (unsigned i = 0; i < 250; ++i) {
        SDL_PumpEvents();
        if ((SDL_GetMouseFocus() == window) == expected)
            return true;
        SDL_Delay(10);
    }
    return SDL_SetError("Cursor probe needs a pointer over the window");
}

bool exercise() {
    auto* window = SDL_CreateWindow("ProcGlass cursor probe", 800, 600, SDL_WINDOW_OPENGL | SDL_WINDOW_MAXIMIZED);
    if (!window)
        return false;
    auto context = SDL_GL_CreateContext(window);
    if (!context || !SDL_GL_SwapWindow(window) || !waitForFocus(window, true))
        return false;

    auto* resize = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
    auto* arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    if (!resize || !arrow || !SDL_SetCursor(resize) || !SDL_SetCursor(arrow))
        return false;
    SDL_CursorFrameInfo frames[2]{};
    for (unsigned i = 0; i < 2; ++i) {
        frames[i] = {SDL_CreateSurface(24, 24, SDL_PIXELFORMAT_RGBA32), 50};
        if (!frames[i].surface || !SDL_FillSurfaceRect(frames[i].surface, nullptr, i ? 0xff00ff00 : 0xff0000ff))
            return false;
    }
    auto* fixed = SDL_CreateColorCursor(frames[0].surface, 0, 0);
    auto* animated = SDL_CreateAnimatedCursor(frames, 2, 0, 0);
    for (auto& frame : frames)
        SDL_DestroySurface(frame.surface);
    if (!fixed || !animated || !SDL_SetCursor(fixed))
        return false;
    if (workers())
        return SDL_SetError("Static cursors started a display reader");

    for (unsigned pass = 0; pass < 2; ++pass) {
        if (!SDL_SetCursor(animated) || !waitForWorkers(1))
            return SDL_SetError("Expected one worker for the animated cursor");
        // Inspect WAYLAND_DEBUG for recurring cursor buffer commits while the main thread sleeps.
        std::fprintf(stderr, "animation %u begin\n", pass);
        SDL_Delay(360);
        std::fprintf(stderr, "animation %u end\n", pass);
        if (!SDL_SetCursor(arrow) || !SDL_HideWindow(window) || !waitForFocus(window, false) ||
            !SDL_ShowWindow(window) || !SDL_GL_SwapWindow(window) || !waitForFocus(window, true) ||
            !SDL_SetCursor(fixed))
            return false;
    }
    if (!SDL_SetCursor(arrow))
        return false;
    SDL_DestroyCursor(animated);
    SDL_DestroyCursor(fixed);
    SDL_DestroyCursor(resize);
    SDL_DestroyCursor(arrow);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    return true;
}
} // namespace

int main() {
    if (!SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "wayland", SDL_HINT_OVERRIDE))
        return 1;
    const bool success = SDL_Init(SDL_INIT_VIDEO) && exercise();
    if (!success)
        std::fprintf(stderr, "%s\n", SDL_GetError());
    SDL_Quit();
    return success && waitForWorkers(0) ? 0 : 1;
}
