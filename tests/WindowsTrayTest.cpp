#include "app/WindowsTray.hpp"
#include "collect/windows/NativeHandle.hpp"

#include <SDL3/SDL.h>

namespace {
using namespace procglass;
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
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&message);
            SDL_Event event{};
            while (SDL_PollEvent(&event))
                (void)primary.handleEvent(event);
            if (opens != i)
                return false;
        }
    }
    WindowsTray successor(countOpen, &opens);
    return successor.claimInstance(name) == DesktopInstance::primary;
}
} // namespace

int main() {
    if (!SDL_Init(SDL_INIT_EVENTS))
        return 1;
    const bool passed = checkSession();
    SDL_Quit();
    return passed ? 0 : 1;
}
