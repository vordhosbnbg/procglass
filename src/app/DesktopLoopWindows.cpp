#include "app/DesktopLoop.hpp"
#include "collect/windows/NativeHandle.hpp"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <utility>

namespace procglass {
struct DesktopLoop::State {
    DesktopLoopCallbacks callbacks;
    HANDLE sample{};
    std::int64_t replay{-1}, animation{-1};
    bool quitting{};
};
DesktopLoop::DesktopLoop(DesktopLoopCallbacks callbacks) : state_(std::make_unique<State>(callbacks)) {}
DesktopLoop::~DesktopLoop() = default;
void DesktopLoop::watchRecorder(std::intptr_t nativeNotification) {
    state_->sample = reinterpret_cast<HANDLE>(nativeNotification);
}
void DesktopLoop::armReplay(std::int64_t deadlineUs) {
    state_->replay = deadlineUs;
}
void DesktopLoop::armAnimation(std::int64_t deadlineUs) {
    state_->animation = deadlineUs;
}
void DesktopLoop::watchDisplay(SDL_Window*) {}
void DesktopLoop::watchTheme() {}
void DesktopLoop::disconnect() {
    quit();
    state_->sample = nullptr;
}
void DesktopLoop::quit() {
    state_->quitting = true;
}
std::int64_t DesktopLoop::nowUs() {
    return static_cast<std::int64_t>(SDL_GetTicksNS() / 1000);
}
bool DesktopLoop::run() {
    auto& state = *state_;
    const auto& callbacks = state.callbacks;
    while (!state.quitting) {
        const auto now = nowUs();
        if (state.replay >= 0 && state.replay <= now) {
            state.replay = -1;
            callbacks.replay(callbacks.context);
        }
        if (state.quitting)
            break;
        if (state.animation >= 0 && state.animation <= nowUs()) {
            state.animation = -1;
            callbacks.animate(callbacks.context);
        }
        if (state.quitting)
            break;
        auto deadline = state.replay;
        if (state.animation >= 0 && (deadline < 0 || state.animation < deadline))
            deadline = state.animation;
        const auto pending = deadline < 0 ? 0 : std::max<std::int64_t>(0, deadline - nowUs());
        const auto timeout =
            deadline < 0 ? INFINITE : static_cast<DWORD>(std::min<std::int64_t>((pending + 999) / 1000, MAXDWORD - 1));
        const DWORD count = state.sample ? 1 : 0;
        const auto result = MsgWaitForMultipleObjectsEx(count, count ? &state.sample : nullptr, timeout, QS_ALLINPUT,
                                                        MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0 + count)
            callbacks.events(callbacks.context, false);
        else if (count && result == WAIT_OBJECT_0)
            callbacks.sample(callbacks.context);
        else if (result != WAIT_TIMEOUT)
            return false;
    }
    return true;
}
} // namespace procglass
