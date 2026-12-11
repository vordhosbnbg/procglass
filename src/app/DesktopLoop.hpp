#pragma once
#include <cstdint>
#include <memory>

struct SDL_Window;

namespace procglass {
struct DesktopLoopCallbacks {
    void* context{};
    void (*sample)(void*){};
    void (*replay)(void*){};
    void (*animate)(void*){};
    void (*events)(void*, bool failed){};
    void (*theme)(void*, bool light){};
};

// Platform readiness feeds the shared desktop controller on the UI thread.
class DesktopLoop {
  public:
    explicit DesktopLoop(DesktopLoopCallbacks callbacks);
    ~DesktopLoop();
    DesktopLoop(const DesktopLoop&) = delete;
    DesktopLoop& operator=(const DesktopLoop&) = delete;
    void watchRecorder(std::intptr_t nativeNotification);
    void armReplay(std::int64_t deadlineUs);
    void armAnimation(std::int64_t deadlineUs);
    void watchDisplay(SDL_Window* window);
    void watchTheme();
    [[nodiscard]] bool run();
    void quit();
    // Disconnect before releasing the recorder and native window.
    void disconnect();
    [[nodiscard]] static std::int64_t nowUs();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass
