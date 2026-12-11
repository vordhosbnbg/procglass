#include "app/DesktopLoop.hpp"
#include "app/DesktopWindowSize.hpp"
#include "collect/windows/NativeHandle.hpp"

namespace {
struct Fixture {
    procglass::DesktopLoop* loop{};
    HANDLE notification{};
    unsigned updates{}, messages{}, replayTicks{}, animationTicks{};
    bool failed{};
};
constexpr auto testMessage = WM_APP + 1;
bool checkDisplaySizes() {
    using Size = procglass::DesktopWindowSize;
    const SDL_Rect large{1920, 0, 3840, 2080};
    const auto first = Size::scaled(Size::initial, 1.f, 2.f, large);
    const auto resized = Size::scaled({2200, 1500}, 2.f, 1.5f, large);
    const auto returnTrip = Size::scaled(resized, 1.5f, 2.f, large);
    const auto small = Size::scaled(Size::initial, 1.f, 2.f, {0, 0, 1366, 728});
    const auto fallback = Size::scaled(Size::initial, 1.f, 0.f, {});
    return first.x == 1800 && first.y == 1200 && resized.x == 1650 && resized.y == 1125 && returnTrip.x == 2200 &&
           returnTrip.y == 1500 && small.x == 1366 && small.y == 728 && fallback.x == 900 && fallback.y == 600;
}
} // namespace
int main() {
    if (!checkDisplaySizes())
        return 1;
    using procglass::DesktopLoop;
    const auto notification = procglass::windows::detail::ownHandle(CreateEventW(nullptr, TRUE, TRUE, nullptr));
    if (!notification)
        return 1;
    MSG message{};
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    Fixture fixture{.notification = notification.get()};
    DesktopLoop loop({
        &fixture,
        [](void* data) {
            auto& fixture = *static_cast<Fixture*>(data);
            ++fixture.updates;
            ResetEvent(fixture.notification);
        },
        [](void* data) {
            auto& fixture = *static_cast<Fixture*>(data);
            ++fixture.replayTicks;
            fixture.failed |= !PostThreadMessageW(GetCurrentThreadId(), testMessage, 0, 0);
        },
        [](void* data) {
            auto& fixture = *static_cast<Fixture*>(data);
            ++fixture.animationTicks;
            fixture.loop->quit();
        },
        [](void* data, bool failed) {
            auto& fixture = *static_cast<Fixture*>(data);
            MSG queued{};
            if (PeekMessageW(&queued, nullptr, testMessage, testMessage, PM_REMOVE)) {
                ++fixture.messages;
                fixture.loop->armAnimation(DesktopLoop::nowUs() + 20000);
            }
            fixture.failed |= failed;
        },
    });
    fixture.loop = &loop;
    loop.watchRecorder(reinterpret_cast<std::intptr_t>(notification.get()));
    loop.armReplay(DesktopLoop::nowUs());
    if (!loop.run() || fixture.failed || fixture.updates != 1 || fixture.messages != 1 || fixture.replayTicks != 1 ||
        fixture.animationTicks != 1)
        return 1;
}
