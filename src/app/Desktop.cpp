#include "app/Desktop.hpp"
#include "app/FrameWork.hpp"
#include "app/HardwareTimeline.hpp"
#include "app/PlasmaTray.hpp"
#include "app/TimelineRenderer.hpp"
#include "app/TitleBar.hpp"
#include "app/WaylandEventSource.hpp"
#include "app/WaylandFrameClock.hpp"
#include "app/WindowIcon.hpp"
#include "app/WindowMove.hpp"
#include "collect/linux/CaptureSchedule.hpp"
#include "collect/linux/CpuRecorder.hpp"
#include "collect/linux/HardwareReplay.hpp"
#include "collect/linux/WorkloadReplay.hpp"
#include "core/WorkloadHistory.hpp"
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>

#include <SDL3/SDL.h>
#include <X11/Xlib.h>
#include <glib-unix.h>

#include <array>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <memory>
#include <string_view>
#include <vector>

namespace procglass {
namespace {
using namespace std::chrono_literals;
constexpr char desktopPortal[] = "org.freedesktop.portal.Desktop";
constexpr char portalPath[] = "/org/freedesktop/portal/desktop";
constexpr char portalSettings[] = "org.freedesktop.portal.Settings";
constexpr char portalAppearance[] = "org.freedesktop.appearance";
constexpr char portalColorScheme[] = "color-scheme";
enum FrameCause : unsigned {
    hardwareChange = 1,
    workloadChange = 2,
    animationTick = 4,
    pointerInput = 8,
    otherInput = 16,
    windowChange = 32
};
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
GSource* deadlineSource(GSourceFunc function, void* data) {
    static GSourceFuncs callbacks{nullptr, nullptr, [](GSource*, GSourceFunc cb, gpointer arg) {return cb(arg); },
                                  nullptr, nullptr, nullptr};
    auto* source = g_source_new(&callbacks, sizeof(GSource));
    g_source_set_callback(source, function, data, nullptr);
    g_source_attach(source, nullptr);
    return source;
}

class Desktop {
  public:
    explicit Desktop(DesktopSource source, WorkloadOptions options)
        : source_(source), workloadOptions_(options), loop_(g_main_loop_new(nullptr, false)),
          tray_(onTrayAction, this) {}
    ~Desktop() {
        g_clear_object(&themePortal_);
        frameClock_.cancel();
        if (animationSource_) {
            g_source_destroy(animationSource_);
            g_source_unref(animationSource_);
        }
        if (sampleSource_)
            g_source_remove(sampleSource_);
        if (replaySource_) {
            g_source_destroy(replaySource_);
            g_source_unref(replaySource_);
        }
        if (displaySource_)
            g_source_remove(displaySource_);
        recorder_.reset();
        renderer_.reset();
        windowMove_.reset();
        SDL_DestroyWindow(window_);
        SDL_Quit();
        g_main_loop_unref(loop_);
    }
    int run() {
        savedPreferences_ = loadPreferences(settingsPath_);
        timeline_.setPreferences(savedPreferences_);
        const char* trace = g_getenv("PROCGLASS_TRACE_FRAMES");
        traceFrames_ = trace && std::string_view(trace) == "1";
        SDL_SetAppMetadata("ProcGlass", PROCGLASS_VERSION, "org.procglass.ProcGlass");
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        if (source_ != DesktopSource::replay) {
            if (source_ == DesktopSource::workloads)
                workloads_ = std::make_unique<WorkloadHistory>(workloadOptions_.fast ? WorkloadHistory::fastFrameLimit
                                                                                     : WorkloadHistory::frameLimit);
            auto result = CpuRecorder::start(bool(workloads_), savedPreferences_.graphs, workloadOptions_);
            if (!result) {
                std::fprintf(stderr, "ProcGlass recorder: %s\n", result.error().c_str());
                return 1;
            }
            recorder_ = std::move(*result);
            sampleSource_ = g_unix_fd_add(
                recorder_->notificationFd(), G_IO_IN,
                [](gint, GIOCondition, gpointer data) -> gboolean {
                    auto& self = *static_cast<Desktop*>(data);
                    const auto previousEnd = self.snapshot_.end;
                    if (!self.recorder_->readLatest(self.snapshot_, self.visible_,
                                                    self.visible_ ? self.workloads_.get() : nullptr,
                                                    self.tray_.needsHardware())) {
                        std::fputs("CPU recorder stopped unexpectedly\n", stderr);
                        self.failed_ = true;
                        g_main_loop_quit(self.loop_);
                    } else
                        self.updateViews(self.snapshot_.end != previousEnd);
                    return G_SOURCE_CONTINUE;
                },
                this);
        } else {
            replay_ = std::make_unique<CpuCapture>(replayDevices(), ReplayCpuReading::ticksPerSecond);
            replayTracking_ = resolveGraphs(savedPreferences_.graphs, replay_->snapshot().devices).tracking;
            workloadReplay_ = std::make_unique<WorkloadReplay>();
            replaySource_ = deadlineSource(
                [](gpointer data) -> gboolean {
                    static_cast<Desktop*>(data)->advanceReplay();
                    return G_SOURCE_CONTINUE;
                },
                this);
            replayOriginUs_ = g_get_monotonic_time();
            advanceReplay();
            // Open with one complete hardware sample.
            replayOriginUs_ -=
                std::chrono::duration_cast<std::chrono::microseconds>(samplingInterval_.duration()).count();
            advanceReplay();
        }
        watchDesktopTheme();
        configureTray();
        const bool trayAvailable = tray_.start();
        updateTray();
        if ((!trayAvailable || !savedPreferences_.startMinimizedInTray) && !openWindow())
            return 1;
        g_main_loop_run(loop_);
        return failed_ ? 1 : 0;
    }

  private:
    static void onTrayAction(void* data, TrayAction action) {
        auto& self = *static_cast<Desktop*>(data);
        if (action == TrayAction::quit) {
            g_main_loop_quit(self.loop_);
        } else if (action == TrayAction::toggleWindow && self.visible_) {
            self.hideWindow();
            self.pumpEvents();
        } else if (!self.openWindow()) {
            self.failed_ = true;
            g_main_loop_quit(self.loop_);
        }
    }

    void armReplayTimer() {
        g_source_set_ready_time(replaySource_, replayOriginUs_ + replaySchedule_.nextDeadline().count() * 1000);
    }

    void advanceReplay() {
        const auto due = replaySchedule_.takeDue(Milliseconds{(g_get_monotonic_time() - replayOriginUs_) / 1000});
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
            replay_->snapshot().publishTo(snapshot_, visible_, tray_.needsHardware());
        }
        if (due.workloads)
            workloadReplay_->observe(*due.workloads,
                                     replayCpu(*due.workloads).busyTicks / (ReplayCpuReading::ticksPerSecond / 100),
                                     replayHardware(*due.workloads), &replayTracking_);
        armReplayTimer();
        if (due.hardware || due.workloads)
            updateViews(due.hardware.has_value());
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
        tray_.configure(savedPreferences_, recorder_ ? recorder_->devices() : replay_->snapshot().devices,
                        trayAdapter_);
    }

    void refreshTrayTooltips(const WorkloadHistory* work) {
        tray_.refreshTooltips(snapshot_.history, snapshot_.hardware, snapshot_.end, work,
                              savedPreferences_.hoverContributors);
    }

    void updateTray(bool refresh = false) {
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

    void updateViews(bool hardwareChanged) {
        if (traceFrames_)
            trace(hardwareChanged ? "sample" : "workload");
        if (hardwareChanged)
            updateTray();
        if (window_)
            pumpEvents(hardwareChanged ? hardwareChange : workloadChange);
    }

    bool openWindow() {
        if (!window_) {
            if (!SDL_Init(SDL_INIT_VIDEO))
                return reportSdlFailure();
            window_ = SDL_CreateWindow(
                source_ != DesktopSource::replay ? "ProcGlass — Live hardware history" : "ProcGlass — Hardware replay",
                900, 600,
                SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIGH_PIXEL_DENSITY);
            if (!window_)
                return reportSdlFailure();
            windowMove_ = std::make_unique<WindowMove>(window_);
            customBar_ = SDL_SetWindowHitTest(
                window_,
                [](SDL_Window* w, const SDL_Point* p, void* data) {
                    int width{}, height{};
                    SDL_GetWindowSize(w, &width, &height);
                    const auto& desktop = *static_cast<Desktop*>(data);
                    const auto hit = desktop.titleBar_.hit(p->x, p->y, width, height,
                                                           (SDL_GetWindowFlags(w) & SDL_WINDOW_MAXIMIZED) != 0);
                    return hit == SDL_HITTEST_DRAGGABLE && desktop.windowMove_->available() ? SDL_HITTEST_NORMAL : hit;
                },
                this);
            if (!customBar_ && !SDL_SetWindowBordered(window_, true))
                return reportSdlFailure();
            if (!setWindowIcon(window_) && traceFrames_)
                std::fprintf(stderr, "procglass window icon unavailable: %s\n", SDL_GetError());
            attachDisplay();
            frameClock_.attach(window_);
            animationSource_ = deadlineSource(
                [](gpointer data) -> gboolean {
                    auto& self = *static_cast<Desktop*>(data);
                    self.pumpEvents(self.needsMotion() ? animationTick : 0u);
                    return G_SOURCE_CONTINUE;
                },
                this);
        }
        refreshAppearance();
        if (!prepareRenderer())
            return false;
        if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) && !SDL_RestoreWindow(window_))
            return reportSdlFailure();
        if (!SDL_ShowWindow(window_) || !SDL_RaiseWindow(window_))
            return reportSdlFailure();
        releaseRenderer_ = false;
        pumpEvents(windowChange);
        return !failed_;
    }

    bool needsMotion() const {
        return retryPresentation_ || titleBar_.moving() || timeline_.animating() ||
               (ImGui::GetCurrentContext() && !ImGui::GetCurrentContext()->InputEventsQueue.empty());
    }

    void refreshAppearance() {
        if (auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_))) {
            const auto hz = mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0
                                ? double(mode->refresh_rate_numerator) / mode->refresh_rate_denominator
                                : mode->refresh_rate;
            if (hz > 0)
                refreshUs_ = std::max<gint64>(1, std::llround(1000000. / hz));
        }
        const float density = SDL_GetWindowPixelDensity(window_);
        const float scale = SDL_GetWindowDisplayScale(window_);
        const bool light = portalLight_.value_or(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_LIGHT);
        auto& appearance = timeline_.appearance();
        appearance.setDesktop(light, density > 0 ? scale / density : 0.f);
        tray_.setLightTheme(appearance.light());
    }

    void watchDesktopTheme() {
        // The portal reports the color scheme before SDL video or the renderer is initialized.
        constexpr auto flags = static_cast<GDBusProxyFlags>(G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES |
                                                            G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START_AT_CONSTRUCTION);
        themePortal_ = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SESSION, flags, nullptr, desktopPortal, portalPath,
                                                     portalSettings, nullptr, nullptr);
        if (!themePortal_)
            return;
        g_signal_connect(themePortal_, "g-signal",
                         G_CALLBACK(+[](GDBusProxy*, gchar*, gchar* signal, GVariant* args, gpointer data) {
                             if (std::string_view(signal) != "SettingChanged" ||
                                 !g_variant_is_of_type(args, G_VARIANT_TYPE("(ssv)")))
                                 return;
                             const char* group;
                             const char* key;
                             g_autoptr(GVariant) value = nullptr;
                             g_variant_get(args, "(&s&sv)", &group, &key, &value);
                             if (std::string_view(group) == portalAppearance &&
                                 std::string_view(key) == portalColorScheme)
                                 static_cast<Desktop*>(data)->applyDesktopTheme(value);
                         }),
                         this);
        g_signal_connect(themePortal_, "notify::g-name-owner", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
                             auto& self = *static_cast<Desktop*>(data);
                             g_autofree char* owner = g_dbus_proxy_get_name_owner(self.themePortal_);
                             if (owner)
                                 self.readDesktopTheme();
                         }),
                         this);
        readDesktopTheme();
    }

    void readDesktopTheme() {
        g_autoptr(GVariant) reply =
            g_dbus_proxy_call_sync(themePortal_, "Read", g_variant_new("(ss)", portalAppearance, portalColorScheme),
                                   G_DBUS_CALL_FLAGS_NONE, 300, nullptr, nullptr);
        if (!reply || !g_variant_is_of_type(reply, G_VARIANT_TYPE("(v)")))
            return;
        g_autoptr(GVariant) value = nullptr;
        g_variant_get(reply, "(v)", &value);
        applyDesktopTheme(value);
    }

    void applyDesktopTheme(GVariant* value) {
        // Some portal versions return an additional variant around the color-scheme value.
        g_autoptr(GVariant) wrapped =
            g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT) ? g_variant_get_variant(value) : nullptr;
        if (wrapped)
            value = wrapped;
        if (!g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
            return;
        const auto scheme = g_variant_get_uint32(value);
        if (scheme > 2 || portalLight_ == (scheme == 2))
            return;
        portalLight_ = scheme == 2;
        auto& appearance = timeline_.appearance();
        appearance.setDesktop(*portalLight_, appearance.scale());
        tray_.setLightTheme(appearance.light());
        if (visible_ && appearance.pending())
            pumpEvents(windowChange);
    }
    void attachDisplay() {
        const auto props = SDL_GetWindowProperties(window_);
        const auto onDisplay = [](gint, GIOCondition condition, gpointer data) -> gboolean {
            auto& self = *static_cast<Desktop*>(data);
            if (condition & (G_IO_ERR | G_IO_HUP)) {
                self.failed_ = true;
                g_main_loop_quit(self.loop_);
            } else
                self.pumpEvents();
            return G_SOURCE_CONTINUE;
        };
        if (auto* wayland = static_cast<wl_display*>(
                SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr))) {
            displaySource_ = watchWaylandDisplay(wayland, onDisplay, this);
        } else if (auto* x11 = static_cast<Display*>(
                       SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr))) {
            displaySource_ = g_unix_fd_add(ConnectionNumber(x11),
                                           static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP), onDisplay, this);
        } else {
            // SDL backends without a native display fd still need their platform event pump.
            displaySource_ = g_timeout_add(
                50,
                [](gpointer data) -> gboolean {
                    static_cast<Desktop*>(data)->pumpEvents();
                    return G_SOURCE_CONTINUE;
                },
                this);
        }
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
            g_main_loop_quit(loop_);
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
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (renderer_ && ImGui_ImplSDL3_ProcessEvent(&event)) {
                if (event.type >= SDL_EVENT_MOUSE_MOTION && event.type <= SDL_EVENT_MOUSE_WHEEL)
                    causes |= pointerInput;
                else if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
                    causes |= windowChange;
                else
                    causes |= otherInput;
            }
            if (customBar_ && windowMove_->available() &&
                windowMove_->handle(event, titleBar_, timeline_.settings().open()))
                applyWindowAction(WindowAction::toggleMaximize);
            switch (event.type) {
            case SDL_EVENT_QUIT:
                g_main_loop_quit(loop_);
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
                    g_main_loop_quit(loop_);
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
                refreshAppearance();
                causes |= windowChange;
                break;
            }
        }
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
                g_main_loop_quit(loop_);
                return;
            }
            if (snapshot_.end != previousEnd)
                updateTray();
            causes |= windowChange;
        }
        if (canPaint && !visible_)
            nextFrameUs_ = 0;
        visible_ = canPaint;
        const auto now = g_get_monotonic_time();
        if (!visible_) {
            frameClock_.cancel();
            pendingCauses_ = 0;
            nextFrameUs_ = 0;
        } else {
            if (frameClock_.takeReady() && needsMotion())
                causes |= animationTick;
            pendingCauses_ |= causes;
            if (pendingCauses_ && !frameClock_.waiting() && (frameClock_.native() || now >= nextFrameUs_)) {
                const auto paintCauses = std::exchange(pendingCauses_, 0u);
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
            pendingCauses_ = 0;
            timeline_.finishDrag();
            timeline_.resetLiveEdge();
            submittedBeforeClose_ += renderer_->submittedFrames();
            renderer_.reset();
            timeline_.releaseHardwarePlots();
            releaseRenderer_ = false;
        }
        // A Wayland callback drives the next commit. A missed acquisition has no
        // commit to carry a callback. Retry it on the display clock as on other backends.
        gint64 deadline = -1;
        if (visible_ && !failed_ && !frameClock_.waiting() && (needsMotion() || pendingCauses_))
            deadline = frameClock_.native() ? now + refreshUs_ : nextFrameUs_;
        g_source_set_ready_time(animationSource_, deadline);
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
        const auto start = g_get_monotonic_time();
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
                     "workload_readings=%zu history_bytes=%zu left_ms=%ld right_ms=%ld capture_ms=%ld window_bytes=%zu "
                     "number_bytes=%zu plot_buffer_maps=%u peak_rankings=%u peak_formats=%u peak_measures=%u "
                     "peak_placements=%u glyph_runs=%u peak_cache_bytes=%zu grid_meshes=%u grid_bytes=%zu "
                     "overlay_meshes=%u overlay_bytes=%zu command_reuses=%u command_records=%u parameter_bytes=%zu "
                     "row_reuses=%u damage_rects=%u\n",
                     start, g_get_monotonic_time() - start, causes, timeline_.displayedRange().begin != range.begin,
                     work.plotScans, work.tessellations, work.chartVertices, work.layouts, work.geometryBytes,
                     allocations() - before, work.submissions, work.presents, work.scalarReadings, work.peakReadings,
                     work.workloadReadings, work.historyBytes, timeline_.displayedRange().begin.count(),
                     timeline_.displayedRange().end.count(), snapshot_.end.count(), work.windowBytes, work.numberBytes,
                     work.plotBufferMaps, work.peakRankings, work.peakFormats, work.peakMeasures, work.peakPlacements,
                     work.glyphRuns, work.peakCacheBytes, work.gridMeshes, work.gridBytes, work.overlayMeshes,
                     work.overlayBytes, work.commandReuses, work.commandRecords, work.parameterBytes, work.rowReuses,
                     work.damageRects);
    }

    void paint(unsigned causes) {
        if (!prepareRenderer()) {
            failed_ = true;
            g_main_loop_quit(loop_);
            return;
        }
        const auto captured = std::max(snapshot_.end, latestWorkload());
        constexpr unsigned dataChanges = hardwareChange | workloadChange;
        auto& context = *ImGui::GetCurrentContext();
        const auto captureStatus = [&] {
            return recorder_ ? recorder_->workloadCaptureStatus() : WorkloadCaptureStatus{WorkloadCaptureMode::replay};
        };
        const bool settingsChanged =
            timeline_.settings().open() && timeline_.settings().captureChanged(captureStatus());
        const bool settled = !(causes & ~(dataChanges | animationTick | pointerInput)) && !titleBar_.moving() &&
                             !settingsChanged && !timeline_.appearance().pending() &&
                             !keysRequireLayout(context.IO, timeline_.panning(), timeline_.view().zooming());
        const bool noInput = context.InputEventsQueue.empty() && !(causes & pointerInput);
        if (settled && noInput && !(causes & ~dataChanges) && !retryPresentation_ && !renderer_->needsRebuild() &&
            timeline_.pinUnchanged(snapshot_.hardware, captured, snapshot_.devices, workloadHistory(),
                                   &snapshot_.stacks))
            return;
        const auto pointer = settled && (causes & pointerInput) ? queuedPointer(context) : std::nullopt;
        auto* damage = causes == animationTick && noInput && !retryPresentation_ ? renderer_->scrollDamage() : nullptr;
        if (settled && (noInput || pointer) && renderer_->beginMotion() &&
            timeline_.drawMotion(snapshot_.hardware, captured, g_get_monotonic_time() / 1000000., renderer_->charts(),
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
            const double now = g_get_monotonic_time() / 1000000.;
            timeline_.appearance().apply(false, now);
            const auto frame = renderer_->beginFrame();
            if (!frame) {
                std::fprintf(stderr, "ProcGlass desktop: %.*s\n", static_cast<int>(frame.error().size()),
                             frame.error().data());
                failed_ = true;
                g_main_loop_quit(loop_);
                return;
            }
            if (!*frame) {
                retryPresentation_ = false;
                return;
            }
            if (customBar_) {
                const auto flags = SDL_GetWindowFlags(window_);
                const auto input = titleBar_.draw(flags & SDL_WINDOW_MAXIMIZED, flags & SDL_WINDOW_INPUT_FOCUS,
                                                  timeline_.appearance(), now);
                if (input != WindowAction::none)
                    action = input;
            }
            timeline_.draw(snapshot_.hardware, captured, snapshot_.devices, workloadHistory(), now, &snapshot_.stacks,
                           customBar_ ? titleBar_.height() : 0, &renderer_->charts(), &renderer_->layer(),
                           captureStatus());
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
            savedPreferences_ = preferences;
            if (!savePreferences(settingsPath_, savedPreferences_))
                std::fprintf(stderr, "ProcGlass could not save %s\n", settingsPath_.c_str());
        }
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
                                            Milliseconds{(g_get_monotonic_time() - replayOriginUs_) / 1000});
                armReplayTimer();
            }
        }
        present(action);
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
        g_main_loop_quit(loop_);
    }

    void trace(const char* event) const {
        const auto selected = timeline_.view().selection();
        const auto* history = workloadHistory();
        const auto* work = history && history->frameCount() ? &history->frame(history->frameCount() - 1) : nullptr;
        std::fprintf(
            stderr,
            "procglass %s us=%" PRId64 " frames=%" PRIu64
            " visible=%d renderer=%d capture_ms=%ld from_ms=%ld to_ms=%ld lane_id=%" PRIu64 " member_id=%" PRIu64
            " theme=%d light=%d plot_focus=%d resource=%d zoom_ms=%ld scale_milli=%d "
            "settings=%d settings_focus=%d ui_pct=%d font_pct=%d animate=%d moving=%d left_ms=%ld follow=%d "
            "dialog_alpha=%d scroll_y=%d sampling_ms=%ld workload_ms=%ld stacked=%d workload_source=%d "
            "workload_id=%" PRIu64 " workload_records=%zu\n",
            event, g_get_monotonic_time(), submittedBeforeClose_ + (renderer_ ? renderer_->submittedFrames() : 0),
            visible_, bool(renderer_), snapshot_.end.count(), selected ? selected->begin.count() : -1L,
            selected ? selected->end.count() : -1L, timeline_.selectedLane().serial, timeline_.selectedMember().serial,
            static_cast<int>(timeline_.appearance().choice()), timeline_.appearance().light(), timeline_.plotFocused(),
            static_cast<int>(timeline_.focus()), timeline_.view().duration().count(),
            static_cast<int>(timeline_.appearance().scale() * 1000), timeline_.settings().open(),
            timeline_.settings().buttonFocused(), timeline_.appearance().uiPercent(),
            timeline_.appearance().fontPercent(), timeline_.appearance().animateTransitions, timeline_.animating(),
            timeline_.displayedRange().begin.count(), timeline_.view().following(),
            static_cast<int>(timeline_.settings().opacity() * 1000), static_cast<int>(timeline_.scrollY()),
            samplingInterval_.duration().count(), latestWorkload().count(), timeline_.settings().stackCpuByCore(),
            work ? static_cast<int>(work->coverage.source) : -1, work ? work->id : std::uint64_t{},
            work ? work->samples.size() : 0);
    }

    const std::filesystem::path settingsPath_{preferencesPath()};
    DesktopPreferences savedPreferences_;
    DesktopSource source_;
    WorkloadOptions workloadOptions_;
    GMainLoop* loop_;
    CpuSnapshot snapshot_;
    std::unique_ptr<WorkloadHistory> workloads_;
    std::unique_ptr<CpuRecorder> recorder_;
    std::unique_ptr<CpuCapture> replay_;
    std::unique_ptr<WorkloadReplay> workloadReplay_;
    SamplingInterval samplingInterval_;
    CaptureSchedule replaySchedule_{true};
    TrackingSources replayTracking_;
    GSource* replaySource_{};
    gint64 replayOriginUs_{};
    Milliseconds replayThermalAt_{};
    unsigned trayAdapter_{missingDevice};
    PlasmaTray tray_;
    GDBusProxy* themePortal_{};
    std::optional<bool> portalLight_;
    SDL_Window* window_{};
    std::unique_ptr<TimelineRenderer> renderer_;
    HardwareTimeline timeline_;
    TitleBar titleBar_;
    std::unique_ptr<WindowMove> windowMove_;
    bool customBar_{};
    guint sampleSource_{};
    guint displaySource_{};
    WaylandFrameClock frameClock_;
    GSource* animationSource_{};
    gint64 refreshUs_{16667}, nextFrameUs_{};
    unsigned pendingCauses_{};
    bool visible_{};
    bool failed_{};
    bool traceFrames_{};
    bool releaseRenderer_{}, retryPresentation_{};
    std::uint64_t submittedBeforeClose_{};
};
} // namespace

int runDesktop(DesktopSource source, WorkloadOptions options) {
    return Desktop{source, options}.run();
}

} // namespace procglass
