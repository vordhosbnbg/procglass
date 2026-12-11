#include "app/WindowsTray.hpp"
#include "collect/windows/NativeHandle.hpp"

#include <SDL3/SDL.h>
#include <shellapi.h>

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
    const bool explorer = argc == 2 && std::string_view(argv[1]) == "--shell";
    if (argc != 1 && !explorer) {
        std::fputs("Usage: procglass_windows_tray_test [--shell]\n", stderr);
        return 2;
    }
    if (!SDL_Init(SDL_INIT_EVENTS))
        return 1;
    const bool passed = explorer ? checkExplorer() : checkSession() && checkRecovery();
    SDL_Quit();
    return passed ? 0 : 1;
}
