#pragma once
#include "app/DesktopPreferences.hpp"
#include "collect/linux/WorkloadOptions.hpp"
#include "core/WorkloadHistory.hpp"
#include <filesystem>

#if defined(_WIN32)
#include "app/WindowsTray.hpp"
#include "collect/windows/Recorder.hpp"

#include <SDL3/SDL.h>

namespace procglass {
using DesktopRecorder = windows::Recorder;
using DesktopTray = WindowsTray;
class TitleBar;

class DesktopWindowMove {
  public:
    explicit DesktopWindowMove(SDL_Window*) {}
    bool available() const {
        return false;
    }
    bool handle(const SDL_Event&, const TitleBar&, bool) {
        return false;
    }
};

inline bool initializeDesktopEvents() {
    // SDL's Win32 event pump dispatches the hidden tray window too.
    return SDL_Init(SDL_INIT_VIDEO);
}
inline DesktopInstance claimDesktopInstance(DesktopTray& tray, bool replay) {
    return tray.claimInstance(replay ? L"org.procglass.ProcGlass.Replay" : L"org.procglass.ProcGlass.Live");
}
inline auto startDesktopRecorder(bool workloads, const DesktopPreferences& preferences, WorkloadOptions options,
                                 [[maybe_unused]] const std::filesystem::path& settings) {
    std::filesystem::path cache;
#ifdef PROCGLASS_WINDOWS_GENERATED
    if (!settings.empty())
        cache = settings.parent_path() / L"nvidia-profile.bin";
#endif
    auto result = DesktopRecorder::start(workloads, preferences.graphs, {}, options.fast, nullptr, std::move(cache));
#ifdef PROCGLASS_WINDOWS_SAMPLER
    if (result && !settings.empty())
        (*result)->discoverNvidiaTask();
    if (result && preferences.nvidiaCounters)
        (*result)->setNvidiaCounters(true, !settings.empty() && preferences.askNvidiaElevationAtStartup);
#elif defined(PROCGLASS_WINDOWS_NVIDIA)
    if (result && preferences.nvidiaCounters)
        (*result)->setNvidiaCounters(true);
#endif
    return result;
}
inline auto recorderNotification(const DesktopRecorder& recorder) {
    return reinterpret_cast<std::intptr_t>(recorder.notification());
}
inline auto processFrameCapacity(WorkloadOptions options) {
    return DesktopRecorder::processFrames(options.fast);
}
inline bool handleTrayEvent(DesktopTray& tray, const SDL_Event& event) {
    return tray.handleEvent(event);
}
inline void stopTray(DesktopTray& tray) {
    tray.stop();
}
} // namespace procglass
#else
#include "app/PlasmaTray.hpp"
#include "app/WindowMove.hpp"
#include "collect/linux/CpuRecorder.hpp"

namespace procglass {
using DesktopRecorder = CpuRecorder;
using DesktopTray = PlasmaTray;
using DesktopWindowMove = WindowMove;
inline bool initializeDesktopEvents() {
    return true; // GLib drives the native tray before SDL video is needed.
}
inline DesktopInstance claimDesktopInstance(DesktopTray&, bool) {
    return DesktopInstance::primary;
}
inline auto startDesktopRecorder(bool workloads, const DesktopPreferences& preferences, WorkloadOptions options,
                                 const std::filesystem::path&) {
    return DesktopRecorder::start(workloads, preferences.graphs, options, preferences.nvidiaCounters);
}
inline std::intptr_t recorderNotification(const DesktopRecorder& recorder) {
    return recorder.notificationFd();
}
inline auto processFrameCapacity(WorkloadOptions options) {
    return options.fast ? WorkloadHistory::fastFrameLimit : WorkloadHistory::frameLimit;
}
inline bool handleTrayEvent(DesktopTray&, const SDL_Event&) {
    return false;
}
inline void stopTray(DesktopTray&) {}
} // namespace procglass
#endif
