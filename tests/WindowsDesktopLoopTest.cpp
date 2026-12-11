#include "app/DesktopLoop.hpp"
#include "collect/windows/NativeHandle.hpp"

namespace {
struct Fixture {
    procglass::DesktopLoop* loop{};
    HANDLE notification{};
    unsigned updates{}, messages{}, replayTicks{}, animationTicks{};
    bool failed{};
};
constexpr auto testMessage = WM_APP + 1;
} // namespace
int main() {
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
