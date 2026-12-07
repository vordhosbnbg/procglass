#include "app/Desktop.hpp"
#include "app/CpuTimeline.hpp"
#include "app/PlasmaTray.hpp"
#include "app/TimelineRenderer.hpp"
#include <imgui_impl_sdl3.h>

#include <SDL3/SDL.h>
#include <X11/Xlib.h>
#include <glib-unix.h>
#include <wayland-client-core.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <memory>

namespace procglass {
namespace {
using namespace std::chrono_literals;
class Desktop {
  public:
    Desktop() : loop_(g_main_loop_new(nullptr, false)), tray_(graph_, onTrayAction, this) {}
    ~Desktop() {
        if (sampleSource_)
            g_source_remove(sampleSource_);
        if (displaySource_)
            g_source_remove(displaySource_);
        renderer_.reset();
        SDL_DestroyWindow(window_);
        SDL_Quit();
        g_main_loop_unref(loop_);
    }
    int run() {
        SDL_SetAppMetadata("ProcGlass", PROCGLASS_VERSION, "org.procglass.ProcGlass");
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        start_ = std::chrono::steady_clock::now();
        advanceReplay();
        if (!tray_.start() && !openWindow())
            return 1;
        sampleSource_ = g_timeout_add(
            1000,
            [](gpointer data) -> gboolean {
                static_cast<Desktop*>(data)->advanceReplay();
                return G_SOURCE_CONTINUE;
            },
            this);
        g_main_loop_run(loop_);
        return failed_ ? 1 : 0;
    }

  private:
    static void onTrayAction(void* data, TrayAction action) {
        auto& self = *static_cast<Desktop*>(data);
        if (action == TrayAction::quit) {
            g_main_loop_quit(self.loop_);
        } else if (!self.openWindow()) {
            self.failed_ = true;
            g_main_loop_quit(self.loop_);
        }
    }

    void advanceReplay() {
        constexpr std::array<double, 12> levels{0.12, 0.1, 0.17, 0.42, 0.82, 1, 0.74, 0.46, 0.25, 0.18, 0, 0.11};
        const auto elapsed = std::chrono::steady_clock::now() - start_;
        const auto tick = std::chrono::duration_cast<std::chrono::seconds>(elapsed);
        const auto end = tick + 1s;
        if (end <= recordedEnd_)
            return;
        // An intentional gap every 16 seconds also exercises the panel's missing-data rendering.
        if (tick.count() % 16 != 15) {
            (void)history_.append({tick, end, levels[tick.count() % levels.size()]});
        }
        recordedEnd_ = end;
        graph_.draw(history_, end);
        tray_.publish();
        if (window_)
            pumpEvents();
        if (visible_)
            paint();
    }

    bool openWindow() {
        if (!window_) {
            if (!SDL_Init(SDL_INIT_VIDEO))
                return reportSdlFailure();
            window_ = SDL_CreateWindow("ProcGlass — CPU replay · last 30 seconds", 540, 200,
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
            if (!window_)
                return reportSdlFailure();
            renderer_ = std::make_unique<TimelineRenderer>();
            if (!renderer_->initialize(window_))
                return reportSdlFailure();
            attachDisplay();
        }
        if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) && !SDL_RestoreWindow(window_))
            return reportSdlFailure();
        if (!SDL_ShowWindow(window_) || !SDL_RaiseWindow(window_))
            return reportSdlFailure();
        visible_ = true;
        pumpEvents();
        return !failed_;
    }

    void attachDisplay() {
        const auto props = SDL_GetWindowProperties(window_);
        int fd = -1;
        if (auto* wayland = static_cast<wl_display*>(
                SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr))) {
            fd = wl_display_get_fd(wayland);
        } else if (auto* x11 = static_cast<Display*>(
                       SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr))) {
            fd = ConnectionNumber(x11);
        }
        if (fd >= 0) {
            displaySource_ = g_unix_fd_add(
                fd, static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP),
                [](gint, GIOCondition condition, gpointer data) -> gboolean {
                    auto& self = *static_cast<Desktop*>(data);
                    if (condition & (G_IO_ERR | G_IO_HUP)) {
                        self.failed_ = true;
                        g_main_loop_quit(self.loop_);
                    } else
                        self.pumpEvents();
                    return G_SOURCE_CONTINUE;
                },
                this);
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

    void closeWindow() {
        if (!tray_.available()) {
            g_main_loop_quit(loop_);
            return;
        }
        SDL_HideWindow(window_);
        visible_ = false;
    }

    void pumpEvents() {
        SDL_Event event;
        bool redraw = false;
        while (SDL_PollEvent(&event)) {
            if (ImGui_ImplSDL3_ProcessEvent(&event))
                redraw = true;
            switch (event.type) {
            case SDL_EVENT_QUIT:
                g_main_loop_quit(loop_);
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                closeWindow();
                break;
            case SDL_EVENT_KEY_DOWN:
                if (event.key.key == SDLK_ESCAPE)
                    closeWindow();
                if (event.key.key == SDLK_Q && (event.key.mod & SDL_KMOD_CTRL))
                    g_main_loop_quit(loop_);
                break;
            case SDL_EVENT_WINDOW_HIDDEN:
            case SDL_EVENT_WINDOW_MINIMIZED:
                visible_ = false;
                break;
            case SDL_EVENT_WINDOW_SHOWN:
            case SDL_EVENT_WINDOW_RESTORED:
                visible_ = true;
                [[fallthrough]];
            case SDL_EVENT_WINDOW_EXPOSED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                redraw = true;
                break;
            }
        }
        if (redraw && visible_)
            paint();
    }

    static bool reportSdlFailure() {
        std::fprintf(stderr, "ProcGlass desktop: %s\n", SDL_GetError());
        return false;
    }
    void paint() {
        const auto frame = renderer_->beginFrame();
        if (!frame) {
            std::fprintf(stderr, "ProcGlass desktop: %.*s\n", static_cast<int>(frame.error().size()),
                         frame.error().data());
            failed_ = true;
            g_main_loop_quit(loop_);
            return;
        }
        if (!*frame)
            return;
        timeline_.draw(history_, recordedEnd_);
        if (renderer_->present())
            return;
        failed_ = true;
        g_main_loop_quit(loop_);
    }

    GMainLoop* loop_;
    CpuHistory history_{30};
    TrayGraph graph_;
    PlasmaTray tray_;
    std::chrono::steady_clock::time_point start_;
    Milliseconds recordedEnd_{};
    SDL_Window* window_{};
    std::unique_ptr<TimelineRenderer> renderer_;
    CpuTimeline timeline_;
    guint sampleSource_{};
    guint displaySource_{};
    bool visible_{};
    bool failed_{};
};
} // namespace

int runTrayReplay() {
    return Desktop{}.run();
}

} // namespace procglass
