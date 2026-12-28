#include "app/Desktop.hpp"
#include "app/DesktopLoop.hpp"
#include "app/DesktopPlatform.hpp"
#include "app/DesktopWindowSize.hpp"
#include "app/DisplayFrameClock.hpp"
#include "app/FrameWork.hpp"
#include "app/HardwareTimeline.hpp"
#include "app/PendingFrame.hpp"
#include "app/TimelineRenderer.hpp"
#include "app/TitleBar.hpp"
#include "app/WindowIcon.hpp"
#include "collect/CaptureSchedule.hpp"
#include "collect/HardwareReplay.hpp"
#include "collect/WorkloadReplay.hpp"
#include "core/WorkloadHistory.hpp"
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
#include "collect/windows/AdaReplay.hpp"
#endif
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>

#include <SDL3/SDL.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <array>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <vector>

namespace procglass {
namespace {
using namespace std::chrono_literals;
// Keep discrete events in ImGui's ordered input queue. A stream of mouse positions can be
// coalesced at presentation time when the retained chart is the only control under the pointer.
std::optional<ImVec2> queuedPointer(const ImGuiContext& context) {
    const auto& events = context.InputEventsQueue;
    if (events.empty() || !std::ranges::all_of(events, [](const ImGuiInputEvent& e) {
            return e.Type == ImGuiInputEventType_MousePos && e.MousePos.MouseSource == ImGuiMouseSource_Mouse;
        }))
        return {};
    return ImVec2{events.back().MousePos.PosX, events.back().MousePos.PosY};
}
bool keysRequireLayout(const ImGuiIO& io, bool panning, bool zooming) {
    for (int i = 0; i < ImGuiKey_NamedKey_COUNT; ++i) {
        if (!io.KeysData[i].Down)
            continue;
        const auto key = ImGuiKey_NamedKey_BEGIN + i;
        if (panning && key == ImGuiKey_MouseMiddle)
            continue;
        // The wheel event started the zoom. Holding its modifier doesn't repeat a shortcut.
        if (zooming && (key == ImGuiKey_LeftCtrl || key == ImGuiKey_RightCtrl || key == ImGuiKey_ReservedForModCtrl ||
                        key == ImGuiKey_MouseWheelY))
            continue;
        return true;
    }
    return false;
}
#ifdef PROCGLASS_WINDOWS_GENERATED
std::optional<bool> askNvidiaProfile(SDL_Window* parent) {
    constexpr SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Use standard readings"},
        {0, 1, "Enable counters"}};
    const SDL_MessageBoxData dialog{
        SDL_MESSAGEBOX_INFORMATION | SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT,
        parent,
        "ProcGlass · NVIDIA performance counters",
        "Measure GPU execution and memory bandwidth every 100 ms on a compatible NVIDIA GPU?\n\n"
        "Experimental outside the tested RTX 3080 Ti and driver 616.64. "
        "ProcGlass generates and validates a profile for your GPU.\n\n"
        "Select one compatible GPU chart. Counters require driver permission, reserve the profiler and increase idle "
        "power. "
        "If access is unavailable, standard readings continue.\n\n"
#ifdef PROCGLASS_WINDOWS_SAMPLER
        "If the driver denies access, you can start a temporary elevated sampler in Settings.\n\n"
#endif
        "You can change this later in Settings under NVIDIA performance counters.",
        2,
        buttons,
        nullptr};
    int choice{};
    if (!SDL_ShowMessageBox(&dialog, &choice))
        return {};
    return choice == 1;
}
#endif

class Desktop {
  public:
    template <class... TrayOptions>
    explicit Desktop(DesktopSource source, WorkloadOptions options, TrayOptions... trayOptions)
        : source_(source), workloadOptions_(options),
          loop_({
              this,
              [](void* data) { static_cast<Desktop*>(data)->collectorReady(); },
              [](void* data) { static_cast<Desktop*>(data)->advanceReplay(); },
              [](void* data) {
                  auto& self = *static_cast<Desktop*>(data);
                  self.pumpEvents(self.needsMotion() ? animationTick : 0u);
              },
              [](void* data, bool failed) {
                  auto& self = *static_cast<Desktop*>(data);
                  if (failed) {
                      self.failed_ = true;
                      self.loop_.quit();
                  } else
                      self.pumpEvents();
              },
              [](void* data, bool light) { static_cast<Desktop*>(data)->applyDesktopTheme(light); },
          }),
          tray_(onTrayAction, this, trayOptions...) {}
    ~Desktop() {
        loop_.disconnect();
        frameClock_.cancel();
        recorder_.reset();
        renderer_.reset();
        windowMove_.reset();
        SDL_DestroyWindow(window_);
        stopTray(tray_);
        SDL_Quit();
    }
    int run(bool showWindow) {
        settingsPath_ = preferencesPath();
        return runSession(showWindow, claimDesktopInstance(tray_, source_ == DesktopSource::replay));
    }
#ifdef _WIN32
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    int runSimulation(bool probe) {
        adaReplay_ = windows::AdaReplay::create();
        if (!adaReplay_)
            return 1;
        savedPreferences_.nvidiaCounters = true;
        timeline_.enableAdaReplay(windows::AdaReplay::slot);
        std::wstring name = windows::AdaReplay::session;
        if (probe)
            name += L".Test." + std::to_wstring(GetCurrentProcessId());
        const auto result = runSession(true, tray_.claimInstance(std::move(name)));
        if (!probe || result)
            return result;
        const auto pin = timeline_.view().selection();
        if (!pin || !submittedBeforeClose_ || !renderer_ || !renderer_->submittedFrames())
            return 1;
        const auto& history = snapshot_.hardware;
        const auto slot = windows::AdaReplay::slot;
        const auto execution = history.valueAt(Metric::gpuExecution, pin->begin, slot);
        const auto bandwidth = history.valueAt(Metric::gpuBandwidth, pin->begin, slot);
        const auto busy = history.valueAt(Metric::gpuBusy, pin->begin, slot);
        std::printf("simulated_ada_slot=%u pinned_ms=%" PRId64 " execution=%g bandwidth=%g busy=%g\n", slot,
                    pin->begin.count(), execution, bandwidth, busy);
        return history.usingGpuCounters(slot) && std::isfinite(execution) && std::isfinite(bandwidth) &&
                       std::isfinite(busy) && !std::isfinite(history.valueAt(Metric::gpuExecution, 12500ms, slot))
                   ? 0
                   : 1;
    }
#endif
    int runProbe(bool expectReopen, WindowsDesktopProbe probe) {
        probe_ = probe;
#ifdef PROCGLASS_WINDOWS_NVIDIA
        savedPreferences_.nvidiaCounters = probe.nvidiaCounters;
#endif
        const auto result =
            runSession(!probe.cold, tray_.claimInstance(L"ProcGlass.Probe." + std::to_wstring(GetCurrentProcessId())));
        if (probe.sample && !probe.inspect)
            return result;
#ifdef PROCGLASS_WINDOWS_NVIDIA
        if (probe.nvidiaCounters) {
            const auto slot = snapshot_.hardware.activeCounterSlot();
            const auto pinned = timeline_.view().selection();
            if (slot >= GpuPercentages::capacity || !pinned)
                return 1;
            const auto exec = snapshot_.hardware.valueAt(Metric::gpuExecution, pinned->begin, slot);
            const auto dram = snapshot_.hardware.valueAt(Metric::gpuBandwidth, pinned->begin, slot);
            const auto busy = snapshot_.hardware.valueAt(Metric::gpuBusy, pinned->begin, slot);
            std::printf("profiled_slot=%zu execution=%g bandwidth=%g busy=%g\n", slot, exec, dram, busy);
            if (!std::isfinite(exec) || !std::isfinite(dram))
                return 1;
        }
#endif
        const auto selected = timeline_.view().selection();
        const auto at = selected ? selected->begin : Milliseconds{-1};
        const auto covered = snapshot_.history.summarize(snapshot_.end - CpuSnapshot::retention, snapshot_.end).covered;
        std::printf("before_hide=%" PRIu64 " final_frames=%" PRIu64 " capture_ms=%" PRId64 " cpu_ms=%" PRId64
                    " pinned_ms=%" PRId64 " hardware=%d processes=%d\n",
                    submittedBeforeClose_, renderer_ ? renderer_->submittedFrames() : std::uint64_t{},
                    snapshot_.end.count(), covered.count(), at.count(), snapshot_.hardware.at(at) != nullptr,
                    workloads_ && workloads_->at(at) != nullptr);
        if (!result && (!renderer_ || !renderer_->submittedFrames() ||
                        (expectReopen && (!submittedBeforeClose_ || !selected || !snapshot_.hardware.at(at) ||
                                          !workloads_ || !workloads_->at(at)))))
            return 1;
        return result;
    }
#endif

  private:
    int runSession(bool showWindow, DesktopInstance instance) {
        switch (instance) {
        case DesktopInstance::activated:
            return 0;
        case DesktopInstance::unavailable:
            std::fputs("ProcGlass could not start or activate this desktop session\n", stderr);
            return 1;
        case DesktopInstance::primary:
            break;
        }
        if (!settingsPath_.empty())
            savedPreferences_ = loadPreferences(settingsPath_);
#ifdef _WIN32
        // A command-line request belongs to this session. Keep the saved
        // cadence when unrelated graph or startup preferences change.
        fastOverride_ = workloadOptions_.fast && !savedPreferences_.fastWindowsWorkloads;
        workloadOptions_.fast |= savedPreferences_.fastWindowsWorkloads;
        savedPreferences_.fastWindowsWorkloads = workloadOptions_.fast;
#endif
        timeline_.setPreferences(savedPreferences_);
        const char* traceSetting = std::getenv("PROCGLASS_TRACE_FRAMES");
        traceFrames_ = traceSetting && std::string_view(traceSetting) == "1";
        SDL_SetAppMetadata("ProcGlass", PROCGLASS_VERSION, "org.procglass.ProcGlass");
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        if (!initializeDesktopEvents()) {
            reportSdlFailure();
            return 1;
        }
        if (SDL_WasInit(SDL_INIT_VIDEO))
            timeline_.appearance().setDesktop(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_LIGHT,
                                              timeline_.appearance().scale());
        if (source_ != DesktopSource::replay) {
            if (source_ == DesktopSource::workloads)
                workloads_ = std::make_unique<WorkloadHistory>(processFrameCapacity(workloadOptions_));
            auto result = startDesktopRecorder(bool(workloads_), savedPreferences_, workloadOptions_, settingsPath_);
            if (!result) {
                std::fprintf(stderr, "ProcGlass recorder: %s\n", result.error().c_str());
                return 1;
            }
            recorder_ = std::move(*result);
            snapshot_.devices = recorder_->devices();
            loop_.watchRecorder(recorderNotification(*recorder_));
#ifdef PROCGLASS_WINDOWS_GENERATED
            // Windows can hide the first dialog of a process launched hidden.
            // Keep the tray responsive and ask on first open in that case.
            // Isolated probes have no settings path. Replay has no recorder.
            if (!settingsPath_.empty() && !savedPreferences_.nvidiaProfilePrompted) {
                STARTUPINFOW startup{};
                GetStartupInfoW(&startup);
                const auto mode = startup.wShowWindow;
                deferProfilePrompt_ =
                    (startup.dwFlags & STARTF_USESHOWWINDOW) &&
                    (mode == SW_HIDE || mode == SW_SHOWMINIMIZED || mode == SW_MINIMIZE || mode == SW_SHOWMINNOACTIVE);
                if (!deferProfilePrompt_)
                    offerProfile();
            }
#endif
        } else {
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
            auto devices = adaReplay_ ? windows::AdaReplay::devices() : replayDevices();
#else
            auto devices = replayDevices();
#endif
            replay_ = std::make_unique<CpuCapture>(std::move(devices), ReplayCpuReading::ticksPerSecond);
            replayTracking_ = resolveGraphs(savedPreferences_.graphs, replay_->snapshot().devices).tracking;
            workloadReplay_ = std::make_unique<WorkloadReplay>();
            replayOriginUs_ = DesktopLoop::nowUs();
            advanceReplay();
            // Open with one complete hardware sample.
            replayOriginUs_ -=
                std::chrono::duration_cast<std::chrono::microseconds>(samplingInterval_.duration()).count();
            advanceReplay();
        }
        loop_.watchTheme();
        configureTray();
        const bool trayAvailable = tray_.start();
        updateTray();
        if (traceFrames_)
            trace(trayAvailable ? "tray-start" : "tray-unavailable");
        if ((showWindow || !trayAvailable || !savedPreferences_.startMinimizedInTray) && !openWindow())
            return 1;
        return loop_.run() && !failed_ ? 0 : 1;
    }

#ifdef PROCGLASS_WINDOWS_GENERATED
    void offerProfile() {
        if (!recorder_->canOfferNvidiaProfile() ||
            !savedPreferences_.offerNvidiaProfile([&] { return askNvidiaProfile(window_); }))
            return;
        timeline_.setPreferences(savedPreferences_);
        recorder_->setNvidiaCounters(savedPreferences_.nvidiaCounters);
        if (!saveSessionPreferences())
            SDL_ShowSimpleMessageBox(
                SDL_MESSAGEBOX_WARNING, "ProcGlass",
                "Your counter choice applies to this session. ProcGlass could not save it for next time.", window_);
    }
#endif

    void collectorReady() {
        const auto previousEnd = snapshot_.end;
        const auto previousCounterSlot = snapshot_.hardware.activeCounterSlot();
        if (!recorder_->readLatest(snapshot_, visible_, visible_ ? workloads_.get() : nullptr, tray_.needsHardware())) {
            std::fputs("CPU recorder stopped unexpectedly\n", stderr);
            failed_ = true;
            loop_.quit();
        } else {
            const bool sourceChanged = previousCounterSlot != snapshot_.hardware.activeCounterSlot() ||
                                       trayActivity_ != snapshot_.hardware.timedActivity();
            updateViews(snapshot_.end != previousEnd || sourceChanged, sourceChanged);
#ifdef _WIN32
            if (probe_.inspect)
                probe_.inspect(snapshot_, *workloads_, timeline_.view(), visible_);
            if (probe_.sample &&
                !probe_.sample(*recorder_, submittedBeforeClose_ + (renderer_ ? renderer_->submittedFrames() : 0),
                               visible_, bool(renderer_)))
                loop_.quit();
#endif
        }
    }

    static void onTrayAction(void* data, TrayAction action) {
        auto& self = *static_cast<Desktop*>(data);
        if (action == TrayAction::quit) {
            self.loop_.quit();
        } else if (action == TrayAction::toggleWindow && self.visible_) {
            self.hideWindow();
            self.pumpEvents();
        } else if (!self.openWindow()) {
            self.failed_ = true;
            self.loop_.quit();
        }
    }

    void armReplayTimer() {
        auto next = replaySchedule_.nextDeadline();
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (adaReplay_)
            next = std::min(next, adaReplay_->nextDeadline());
#endif
        loop_.armReplay(replayOriginUs_ + next.count() * 1000);
    }

    void advanceReplay() {
        const Milliseconds now{(DesktopLoop::nowUs() - replayOriginUs_) / 1000};
        const auto due = replaySchedule_.takeDue(now);
        bool changed = due.hardware.has_value();
        if (due.hardware) {
            const auto cpu = replayCpuReading(*due.hardware);
            replay_->observe(*due.hardware, *due.hardware, cpu.aggregate,
                             replayHardware(*due.hardware, replayTracking_), samplingInterval_,
                             replayTracking_.cpuDetails ? std::span(cpu.logical)
                                                        : std::span<const std::optional<CpuCounters>>{});
            if (*due.hardware >= replayThermalAt_) {
                replay_->observeTemperatures(*due.hardware, *due.hardware, replayTemperatures(*due.hardware),
                                             replayTracking_, std::max(1000ms, samplingInterval_.duration()));
                replayThermalAt_ = *due.hardware + 1s;
            }
        }
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (adaReplay_) {
            const bool enabled = savedPreferences_.nvidiaCounters && replayTracking_.gpuBusy[windows::AdaReplay::slot];
            changed |= adaReplay_->advance(*replay_, now, enabled);
        }
#endif
        const auto previousSlot = snapshot_.hardware.activeCounterSlot();
        if (changed)
            replay_->snapshot().publishTo(snapshot_, visible_, tray_.needsHardware());
        if (due.workloads) {
            auto hardware = replayHardware(*due.workloads);
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
            // The synthetic counter stream contains no per-client measurements.
            if (adaReplay_)
                hardware.gpu.percent[windows::AdaReplay::slot] = GpuPercentages::missing;
#endif
            workloadReplay_->observe(*due.workloads,
                                     replayCpu(*due.workloads).busyTicks / (ReplayCpuReading::ticksPerSecond / 100),
                                     hardware, &replayTracking_);
        }
        armReplayTimer();
        if (changed || due.workloads)
            updateViews(changed, previousSlot != snapshot_.hardware.activeCounterSlot());
    }

    const WorkloadHistory* workloadHistory() const {
        return workloadReplay_ ? &workloadReplay_->history() : workloads_.get();
    }

    Milliseconds latestWorkload() const {
        const auto* work = workloadHistory();
        return work && work->frameCount() ? work->frame(work->frameCount() - 1).end : -1ms;
    }

    void configureTray() {
        trayAdapter_ = timeline_.gpuSlot();
        trayActivity_ = snapshot_.hardware.timedActivity();
        tray_.configure(savedPreferences_, recorder_ ? snapshot_.devices : replay_->snapshot().devices, trayAdapter_);
    }

    void refreshTrayTooltips(const WorkloadHistory* work) {
        tray_.refreshTooltips(snapshot_.history, snapshot_.hardware, snapshot_.end, work,
                              savedPreferences_.hoverContributors);
    }

    void updateTray(bool refresh = false) {
        if (trayActivity_ != snapshot_.hardware.timedActivity()) {
            configureTray();
            refresh = true;
        }
        if (tray_.tooltipsDue(snapshot_.end, refresh)) {
            if (recorder_ && workloads_ && savedPreferences_.hoverContributors) {
                recorder_->inspectWorkloads(this, [](void* data, const WorkloadHistory& work) {
                    static_cast<Desktop*>(data)->refreshTrayTooltips(&work);
                });
            } else
                refreshTrayTooltips(workloadHistory());
        }
        tray_.update(snapshot_.history, snapshot_.hardware, snapshot_.end);
    }

    void updateViews(bool hardwareChanged, bool refreshTooltips = false) {
        if (traceFrames_)
            trace(hardwareChanged ? "sample" : "workload");
        if (hardwareChanged)
            updateTray(refreshTooltips);
        if (window_)
            pumpEvents(hardwareChanged ? hardwareChange : workloadChange);
    }

    bool openWindow() {
        if (!window_) {
            if (!SDL_WasInit(SDL_INIT_VIDEO) && !SDL_Init(SDL_INIT_VIDEO))
                return reportSdlFailure();
            const auto size = windowSize_.first();
            const char* title =
                source_ != DesktopSource::replay ? "ProcGlass — Live hardware history" : "ProcGlass — Hardware replay";
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
            if (adaReplay_)
                title = "ProcGlass — Simulated Ada replay";
#endif
            window_ = SDL_CreateWindow(title, size.x, size.y,
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS |
                                           SDL_WINDOW_HIGH_PIXEL_DENSITY);
            if (!window_)
                return reportSdlFailure();
            windowMove_ = std::make_unique<DesktopWindowMove>(window_);
            customBar_ = SDL_SetWindowHitTest(
                window_,
                [](SDL_Window* w, const SDL_Point* p, void* data) {
                    int width{}, height{};
                    SDL_GetWindowSize(w, &width, &height);
                    const auto& desktop = *static_cast<Desktop*>(data);
                    const auto hit = desktop.timeline_.titleBar().hit(
                        p->x, p->y, width, height, (SDL_GetWindowFlags(w) & SDL_WINDOW_MAXIMIZED) != 0);
                    return hit == SDL_HITTEST_DRAGGABLE && desktop.windowMove_->available() ? SDL_HITTEST_NORMAL : hit;
                },
                this);
            if (!customBar_ && !SDL_SetWindowBordered(window_, true))
                return reportSdlFailure();
            if (!setWindowIcon(window_) && traceFrames_)
                std::fprintf(stderr, "procglass window icon unavailable: %s\n", SDL_GetError());
            loop_.watchDisplay(window_);
            frameClock_.attach(window_);
        }
        refreshAppearance();
        if (!prepareRenderer())
            return false;
        if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) && !SDL_RestoreWindow(window_))
            return reportSdlFailure();
        if (!SDL_ShowWindow(window_) || !SDL_RaiseWindow(window_))
            return reportSdlFailure();
        releaseRenderer_ = false;
#ifdef PROCGLASS_WINDOWS_GENERATED
        if (std::exchange(deferProfilePrompt_, false))
            offerProfile();
#endif
        pumpEvents(windowChange);
        return !failed_;
    }

    bool needsMotion() const {
        return retryPresentation_ || timeline_.animating() ||
               (ImGui::GetCurrentContext() && !ImGui::GetCurrentContext()->InputEventsQueue.empty());
    }

    void refreshAppearance() {
        if (auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_))) {
            const auto hz = mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0
                                ? double(mode->refresh_rate_numerator) / mode->refresh_rate_denominator
                                : mode->refresh_rate;
            if (hz > 0)
                refreshUs_ = std::max<std::int64_t>(1, std::llround(1000000. / hz));
        }
        const float density = SDL_GetWindowPixelDensity(window_);
        const float scale = SDL_GetWindowDisplayScale(window_);
        windowSize_.refresh(window_, scale);
        const bool light = portalLight_.value_or(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_LIGHT);
        auto& appearance = timeline_.appearance();
        appearance.setDesktop(light, density > 0 ? scale / density : 0.f);
        tray_.setLightTheme(appearance.light());
    }

    void applyDesktopTheme(bool light) {
        portalLight_ = light;
        auto& appearance = timeline_.appearance();
        appearance.setDesktop(light, appearance.scale());
        tray_.setLightTheme(appearance.light());
        if (visible_ && appearance.pending())
            pumpEvents(windowChange);
    }

    void applyWindowAction(WindowAction action) {
        switch (action) {
        case WindowAction::minimize:
            SDL_MinimizeWindow(window_);
            break;
        case WindowAction::toggleMaximize:
            if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED)
                SDL_RestoreWindow(window_);
            else
                SDL_MaximizeWindow(window_);
            break;
        case WindowAction::close:
            closeWindow();
            break;
        case WindowAction::none:
            break;
        }
    }

    void closeWindow() {
        if (!tray_.available() || !timeline_.settings().preferences.minimizeToTrayOnClose) {
            loop_.quit();
            return;
        }
        hideWindow();
    }

    void hideWindow() {
        if (SDL_HideWindow(window_))
            releaseRenderer_ = true;
        else
            reportSdlFailure();
    }

    void pumpEvents(unsigned causes = 0) {
        if (pumping_) {
            pendingFrame_.causes |= causes;
            return;
        }
        pumping_ = true;
        struct PumpGuard {
            bool& active;
            ~PumpGuard() {
                active = false;
            }
        } guard{pumping_};
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (handleTrayEvent(tray_, event))
                continue;
            if (renderer_ && ImGui_ImplSDL3_ProcessEvent(&event)) {
                if (event.type >= SDL_EVENT_MOUSE_MOTION && event.type <= SDL_EVENT_MOUSE_WHEEL)
                    causes |= pointerInput;
                else if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
                    causes |= windowChange;
                else
                    causes |= otherInput;
            }
            if (customBar_ && windowMove_->available() &&
                windowMove_->handle(event, timeline_.titleBar(), timeline_.settings().open()))
                applyWindowAction(WindowAction::toggleMaximize);
            switch (event.type) {
            case SDL_EVENT_QUIT:
                loop_.quit();
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                closeWindow();
                break;
            case SDL_EVENT_KEY_DOWN:
                if (event.key.key == SDLK_ESCAPE && !timeline_.editing() &&
                    (!renderer_ ||
                     (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !ImGui::GetIO().WantTextInput)))
                    closeWindow();
                if (event.key.key == SDLK_Q && (event.key.mod & SDL_KMOD_CTRL))
                    loop_.quit();
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                timeline_.cancelDrag();
                break;
            case SDL_EVENT_WINDOW_HIDDEN:
            case SDL_EVENT_WINDOW_MINIMIZED:
            case SDL_EVENT_WINDOW_OCCLUDED:
                timeline_.cancelDrag();
                timeline_.resetLiveEdge();
                break;
            case SDL_EVENT_WINDOW_SHOWN:
            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_EXPOSED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_SYSTEM_THEME_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
                if (window_)
                    refreshAppearance();
                else if (event.type == SDL_EVENT_SYSTEM_THEME_CHANGED)
                    applyDesktopTheme(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_LIGHT);
                causes |= windowChange;
                break;
            }
        }
        if (!window_)
            return;
        // Wayland reports compositor minimization as occlusion and restoration as exposure.
        // Take the final flags after draining events; an expose can also accompany a hidden resize.
        const auto flags = SDL_GetWindowFlags(window_);
        const bool canPaint =
            !releaseRenderer_ && !(flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED));
        if (canPaint && !visible_) {
            const auto previousEnd = snapshot_.end;
            if (replay_)
                replay_->snapshot().publishTo(snapshot_, true);
            if (recorder_ && !recorder_->readLatest(snapshot_, true, workloads_.get())) {
                failed_ = true;
                loop_.quit();
                return;
            }
            if (snapshot_.end != previousEnd || trayActivity_ != snapshot_.hardware.timedActivity())
                updateTray();
            causes |= windowChange;
        }
        if (canPaint && !visible_)
            nextFrameUs_ = 0;
        visible_ = canPaint;
        const auto now = DesktopLoop::nowUs();
        std::int64_t readyAt{};
        if (!visible_) {
            frameClock_.cancel();
            pendingFrame_ = {};
            nextFrameUs_ = 0;
        } else {
            if (frameClock_.takeReady() && needsMotion())
                causes |= animationTick;
            pendingFrame_.causes |= causes;
            const bool awaitWorkload = snapshot_.workloadPending && !timeline_.appearance().animateTransitions &&
                                       timeline_.view().following() && !needsMotion();
            readyAt = pendingFrame_.readyAt(now, frameClock_.native() ? 0 : nextFrameUs_, awaitWorkload);
            if (pendingFrame_.causes && !frameClock_.waiting() && now >= readyAt) {
                const auto paintCauses = pendingFrame_.take();
                if (traceFrames_)
                    paintTraced(paintCauses);
                else
                    paint(paintCauses);
                // Preserve the phase across ordinary timer jitter and skip missed deadlines.
                if (!frameClock_.native()) {
                    if (!nextFrameUs_)
                        nextFrameUs_ = now;
                    nextFrameUs_ += ((now - nextFrameUs_) / refreshUs_ + 1) * refreshUs_;
                }
            }
        }
        if (releaseRenderer_ && renderer_) {
            visible_ = false;
            frameClock_.cancel();
            pendingFrame_ = {};
            timeline_.finishDrag();
            timeline_.resetLiveEdge();
            submittedBeforeClose_ += renderer_->submittedFrames();
            renderer_.reset();
            timeline_.releaseHardwarePlots();
            releaseRenderer_ = false;
            if (traceFrames_)
                trace("renderer-released");
        }
        // A Wayland callback drives the next commit. A missed acquisition has no
        // commit to carry a callback. Retry it on the display clock as on other backends.
        std::int64_t deadline = -1;
        if (visible_ && !failed_ && !frameClock_.waiting() && (needsMotion() || pendingFrame_.causes))
            deadline = readyAt > now ? readyAt : frameClock_.native() ? now + refreshUs_ : nextFrameUs_;
        loop_.armAnimation(deadline);
    }

    static bool reportSdlFailure() {
        std::fprintf(stderr, "ProcGlass desktop: %s\n", SDL_GetError());
        return false;
    }
    bool prepareRenderer() {
        if (renderer_)
            return true;
        renderer_ = std::make_unique<TimelineRenderer>();
        if (!renderer_->initialize(window_, traceFrames_))
            return reportSdlFailure();
        timeline_.appearance().apply(true);
        return true;
    }

    void paintTraced(unsigned causes) {
        const auto start = DesktopLoop::nowUs();
        const auto range = timeline_.displayedRange();
        const auto allocations = [] {
            const auto* context = ImGui::GetCurrentContext();
            return context ? context->DebugAllocInfo.TotalAllocCount : 0;
        };
        const int before = allocations();
        FrameWork work{.startedUs = start};
        FrameWork::current = &work;
        paint(causes);
        FrameWork::current = nullptr;
        std::fprintf(stderr,
                     "procglass work us=%" PRId64 " duration_us=%" PRId64 " causes=%u moved=%d "
                     "plot_scans=%u tessellations=%u chart_vertices=%u layouts=%u geometry_bytes=%zu "
                     "imgui_allocs=%d submissions=%u presents_queued=%u scalar_readings=%zu peak_readings=%zu "
                     "workload_readings=%zu history_bytes=%zu left_ms=%" PRId64 " right_ms=%" PRId64
                     " capture_ms=%" PRId64 " window_bytes=%zu "
                     "number_bytes=%zu plot_buffer_maps=%u peak_rankings=%u peak_formats=%u peak_measures=%u "
                     "peak_placements=%u glyph_runs=%u peak_cache_bytes=%zu grid_meshes=%u grid_bytes=%zu "
                     "overlay_meshes=%u overlay_bytes=%zu command_reuses=%u command_records=%u parameter_bytes=%zu "
                     "row_reuses=%u damage_rects=%u line_updates=%u transfer_records=%u\n",
                     start, DesktopLoop::nowUs() - start, causes, timeline_.displayedRange().begin != range.begin,
                     work.plotScans, work.tessellations, work.chartVertices, work.layouts, work.geometryBytes,
                     allocations() - before, work.submissions, work.presents, work.scalarReadings, work.peakReadings,
                     work.workloadReadings, work.historyBytes, timeline_.displayedRange().begin.count(),
                     timeline_.displayedRange().end.count(), snapshot_.end.count(), work.windowBytes, work.numberBytes,
                     work.plotBufferMaps, work.peakRankings, work.peakFormats, work.peakMeasures, work.peakPlacements,
                     work.glyphRuns, work.peakCacheBytes, work.gridMeshes, work.gridBytes, work.overlayMeshes,
                     work.overlayBytes, work.commandReuses, work.commandRecords, work.parameterBytes, work.rowReuses,
                     work.damageRects, work.lineUpdates, work.transferRecords);
    }

    void paint(unsigned causes) {
        if (!prepareRenderer()) {
            failed_ = true;
            loop_.quit();
            return;
        }
        auto captured = std::max(snapshot_.end, latestWorkload());
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (adaReplay_)
            captured = std::max(captured, windows::AdaReplay::latestCounterEnd(snapshot_.hardware));
#endif
        constexpr unsigned dataChanges = hardwareChange | workloadChange;
        auto& context = *ImGui::GetCurrentContext();
        const auto captureStatus = [&] {
            return recorder_ ? recorder_->workloadCaptureStatus() : WorkloadCaptureStatus{WorkloadCaptureMode::replay};
        };
        const bool settingsChanged =
            timeline_.settings().open() && timeline_.settings().captureChanged(captureStatus());
        const bool settled = !(causes & ~(dataChanges | animationTick | pointerInput)) &&
                             !timeline_.titleBar().moving() && !settingsChanged && !timeline_.appearance().pending() &&
                             !keysRequireLayout(context.IO, timeline_.panning(), timeline_.view().zooming());
        const bool noInput = context.InputEventsQueue.empty() && !(causes & pointerInput);
        if (settled && noInput && !(causes & ~dataChanges) && !retryPresentation_ && !renderer_->needsRebuild() &&
            timeline_.pinUnchanged(snapshot_.hardware, captured, snapshot_.devices, workloadHistory(),
                                   &snapshot_.stacks))
            return;
        const auto pointer = settled && (causes & pointerInput) ? queuedPointer(context) : std::nullopt;
        auto* damage = causes == animationTick && noInput && !retryPresentation_ ? renderer_->scrollDamage() : nullptr;
        if (settled && (noInput || pointer) && renderer_->beginMotion() &&
            timeline_.drawMotion(snapshot_.hardware, captured, DesktopLoop::nowUs() / 1000000., renderer_->charts(),
                                 renderer_->layer(), workloadHistory(), &snapshot_.stacks, pointer,
                                 (causes & dataChanges) ? &snapshot_.devices : nullptr, !(causes & dataChanges),
                                 damage)) {
            if (pointer) {
                context.InputEventsTrail.resize(0);
                ImGui::UpdateInputEvents(false);
            }
            present(WindowAction::none);
            return;
        }
        // Resolve discrete input before submission. A second layout can consume focus
        // restoration or a preference change without presenting the obsolete state.
        WindowAction action = WindowAction::none;
        for (int pass = 0; pass < 2; ++pass) {
            const double now = DesktopLoop::nowUs() / 1000000.;
            timeline_.appearance().apply(false, now);
            const auto frame = renderer_->beginFrame();
            if (!frame) {
                std::fprintf(stderr, "ProcGlass desktop: %.*s\n", static_cast<int>(frame.error().size()),
                             frame.error().data());
                failed_ = true;
                loop_.quit();
                return;
            }
            if (!*frame) {
                retryPresentation_ = false;
                return;
            }
            const auto flags = SDL_GetWindowFlags(window_);
            const WindowState state{customBar_, bool(flags & SDL_WINDOW_MAXIMIZED),
                                    bool(flags & SDL_WINDOW_INPUT_FOCUS)};
            const auto input =
                timeline_.draw(snapshot_.hardware, captured, snapshot_.devices, workloadHistory(), now,
                               &snapshot_.stacks, state, &renderer_->charts(), &renderer_->layer(), captureStatus());
            if (input != WindowAction::none)
                action = input;
            if (pass || (!timeline_.layoutChanged() && !timeline_.appearance().pending()))
                break;
            ImGui::EndFrame();
        }
        bool tooltipChanged = false;
        bool trayChanged = trayAdapter_ != timeline_.gpuSlot();
        if (timeline_.takePreferencesChanged()) {
            const auto& preferences = timeline_.settings().preferences;
            tooltipChanged = savedPreferences_.hoverContributors != preferences.hoverContributors;
            const bool layoutChanged = savedPreferences_.graphs != preferences.graphs;
            trayChanged |= layoutChanged || savedPreferences_.hiddenTrayGraphs != preferences.hiddenTrayGraphs;
            if (layoutChanged) {
                if (recorder_)
                    recorder_->setGraphLayout(preferences.graphs);
                if (replay_) {
                    replayTracking_ = resolveGraphs(preferences.graphs, replay_->snapshot().devices).tracking;
                    replay_->retainSources(replayTracking_);
                    workloadReplay_->retainSources(replayTracking_);
                }
            }
#if defined(__linux__) || defined(PROCGLASS_WINDOWS_NVIDIA)
            if (recorder_ && preferences.nvidiaCounters != savedPreferences_.nvidiaCounters)
                recorder_->setNvidiaCounters(preferences.nvidiaCounters);
#endif
#ifdef _WIN32
            if (preferences.fastWindowsWorkloads != savedPreferences_.fastWindowsWorkloads) {
                fastOverride_ = false;
                if (recorder_)
                    recorder_->setFastWorkloads(preferences.fastWindowsWorkloads);
            }
#endif
            savedPreferences_ = preferences;
            if (!settingsPath_.empty() && !saveSessionPreferences()) {
                const auto utf8Path = settingsPath_.u8string();
                std::fprintf(stderr, "ProcGlass could not save %s\n", reinterpret_cast<const char*>(utf8Path.c_str()));
            }
        }
#ifdef PROCGLASS_WINDOWS_SAMPLER
        // A manual retry is separate from the next-launch preference.
        if (timeline_.takeNvidiaElevationRequest() && recorder_)
            (void)recorder_->requestNvidiaElevation();
        if (const auto action = timeline_.takeNvidiaTaskAction();
            recorder_ && action != windows::NvidiaTaskAction::none)
            (void)recorder_->configureNvidiaTask(action);
#endif
        tray_.setLightTheme(timeline_.appearance().light());
        if (trayChanged)
            configureTray();
        if (trayChanged || tooltipChanged)
            updateTray(true);
        if (samplingInterval_ != timeline_.settings().samplingInterval()) {
            samplingInterval_ = timeline_.settings().samplingInterval();
            if (recorder_)
                recorder_->setSamplingInterval(samplingInterval_);
            else {
                replaySchedule_.setInterval(samplingInterval_,
                                            Milliseconds{(DesktopLoop::nowUs() - replayOriginUs_) / 1000});
                armReplayTimer();
            }
        }
        present(action);
    }

    bool saveSessionPreferences() const {
#ifdef _WIN32
        if (fastOverride_) {
            auto persisted = savedPreferences_;
            persisted.fastWindowsWorkloads = false;
            return savePreferences(settingsPath_, persisted);
        }
#endif
        return savePreferences(settingsPath_, savedPreferences_);
    }

    void present(WindowAction action) {
        const auto before = renderer_->submittedFrames();
        if (renderer_->present(&frameClock_)) {
            retryPresentation_ = renderer_->submittedFrames() == before || renderer_->needsRebuild();
            if (traceFrames_ && !retryPresentation_)
                trace("frame");
            applyWindowAction(action);
            return;
        }
        failed_ = true;
        loop_.quit();
    }

    void trace(const char* event) const {
        const auto selected = timeline_.view().selection();
        const auto* history = workloadHistory();
        const auto* work = history && history->frameCount() ? &history->frame(history->frameCount() - 1) : nullptr;
        std::fprintf(
            stderr,
            "procglass %s us=%" PRId64 " frames=%" PRIu64 " visible=%d renderer=%d capture_ms=%" PRId64
            " from_ms=%" PRId64 " to_ms=%" PRId64 " lane_id=%" PRIu64 " member_id=%" PRIu64
            " theme=%d light=%d plot_focus=%d resource=%d zoom_ms=%" PRId64 " scale_milli=%d "
            "settings=%d settings_focus=%d ui_pct=%d font_pct=%d animate=%d moving=%d left_ms=%" PRId64 " follow=%d "
            "dialog_alpha=%d scroll_y=%d sampling_ms=%" PRId64 " workload_ms=%" PRId64 " stacked=%d workload_source=%d "
            "workload_id=%" PRIu64 " workload_records=%zu\n",
            event, DesktopLoop::nowUs(), submittedBeforeClose_ + (renderer_ ? renderer_->submittedFrames() : 0),
            visible_, bool(renderer_), snapshot_.end.count(), selected ? selected->begin.count() : std::int64_t{-1},
            selected ? selected->end.count() : std::int64_t{-1}, timeline_.selectedLane().serial,
            timeline_.selectedMember().serial, static_cast<int>(timeline_.appearance().choice()),
            timeline_.appearance().light(), timeline_.plotFocused(), static_cast<int>(timeline_.focus()),
            timeline_.view().duration().count(), static_cast<int>(timeline_.appearance().scale() * 1000),
            timeline_.settings().open(), timeline_.settings().buttonFocused(), timeline_.appearance().uiPercent(),
            timeline_.appearance().fontPercent(), timeline_.appearance().animateTransitions, timeline_.animating(),
            timeline_.displayedRange().begin.count(), timeline_.view().following(),
            static_cast<int>(timeline_.settings().opacity() * 1000), static_cast<int>(timeline_.scrollY()),
            samplingInterval_.duration().count(), latestWorkload().count(), timeline_.settings().stackCpuByCore(),
            work ? static_cast<int>(work->coverage.source) : -1, work ? work->id : std::uint64_t{},
            work ? work->samples.size() : 0);
    }

    std::filesystem::path settingsPath_;
    DesktopPreferences savedPreferences_;
#ifdef _WIN32
    bool fastOverride_{};
#ifdef PROCGLASS_WINDOWS_GENERATED
    bool deferProfilePrompt_{};
#endif
    WindowsDesktopProbe probe_;
#endif
    DesktopSource source_;
    WorkloadOptions workloadOptions_;
    DesktopLoop loop_;
    CpuSnapshot snapshot_;
    std::unique_ptr<WorkloadHistory> workloads_;
    std::unique_ptr<DesktopRecorder> recorder_;
    std::unique_ptr<CpuCapture> replay_;
    std::unique_ptr<WorkloadReplay> workloadReplay_;
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
    std::unique_ptr<windows::AdaReplay> adaReplay_;
#endif
    SamplingInterval samplingInterval_;
    CaptureSchedule replaySchedule_{true};
    TrackingSources replayTracking_;
    std::int64_t replayOriginUs_{};
    Milliseconds replayThermalAt_{};
    unsigned trayAdapter_{missingDevice};
    std::size_t trayActivity_{GpuPercentages::capacity};
    DesktopTray tray_;
    std::optional<bool> portalLight_;
    SDL_Window* window_{};
    DesktopWindowSize windowSize_;
    std::unique_ptr<TimelineRenderer> renderer_;
    HardwareTimeline timeline_;
    std::unique_ptr<DesktopWindowMove> windowMove_;
    bool customBar_{};
    DisplayFrameClock frameClock_;
    std::int64_t refreshUs_{16667}, nextFrameUs_{};
    PendingFrame pendingFrame_;
    bool visible_{};
    bool failed_{};
    bool traceFrames_{};
    bool pumping_{};
    bool releaseRenderer_{}, retryPresentation_{};
    std::uint64_t submittedBeforeClose_{};
};
} // namespace

#ifdef _WIN32
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
int runAdaReplay(WindowsTray::NotifyIcon notify) {
    return std::make_unique<Desktop>(DesktopSource::replay, WorkloadOptions{}, notify)
        ->runSimulation(notify != nullptr);
}
#endif
int runWindowsDesktopProbe(WindowsTray::NotifyIcon notify, bool expectReopen, WindowsDesktopProbe probe) {
    WorkloadOptions options{};
    options.fast = probe.fast;
    return std::make_unique<Desktop>(DesktopSource::workloads, options, notify)->runProbe(expectReopen, probe);
}
#endif

int runDesktop(DesktopSource source, WorkloadOptions options, bool showWindow) {
    return std::make_unique<Desktop>(source, options)->run(showWindow);
}

} // namespace procglass
