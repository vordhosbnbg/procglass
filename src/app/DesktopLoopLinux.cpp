#include "app/DesktopLoop.hpp"
#include "app/WaylandEventSource.hpp"

#include <SDL3/SDL.h>
#include <X11/Xlib.h>
#include <gio/gio.h>

#include <optional>
#include <string_view>

namespace procglass {
namespace {
constexpr char desktopPortal[] = "org.freedesktop.portal.Desktop";
constexpr char portalPath[] = "/org/freedesktop/portal/desktop";
constexpr char portalSettings[] = "org.freedesktop.portal.Settings";
constexpr char portalAppearance[] = "org.freedesktop.appearance";
constexpr char portalColorScheme[] = "color-scheme";
GSource* deadlineSource(GSourceFunc function, void* data) {
    static GSourceFuncs callbacks{nullptr, nullptr, [](GSource*, GSourceFunc cb, gpointer arg) { return cb(arg); },
                                  nullptr, nullptr, nullptr};
    auto* source = g_source_new(&callbacks, sizeof(GSource));
    g_source_set_ready_time(source, -1);
    g_source_set_callback(source, function, data, nullptr);
    g_source_attach(source, nullptr);
    return source;
}
} // namespace
struct DesktopLoop::State {
    explicit State(DesktopLoopCallbacks handler) : callbacks(handler) {}
    DesktopLoopCallbacks callbacks;
    GMainLoop* loop{g_main_loop_new(nullptr, false)};
    GSource* replay{};
    GSource* animation{};
    guint sample{}, display{};
    GDBusProxy* themePortal{};
    std::optional<bool> portalLight;
    bool quitting{};

    void readTheme() {
        g_autoptr(GVariant) reply =
            g_dbus_proxy_call_sync(themePortal, "Read", g_variant_new("(ss)", portalAppearance, portalColorScheme),
                                   G_DBUS_CALL_FLAGS_NONE, 300, nullptr, nullptr);
        if (!reply || !g_variant_is_of_type(reply, G_VARIANT_TYPE("(v)")))
            return;
        g_autoptr(GVariant) value = nullptr;
        g_variant_get(reply, "(v)", &value);
        applyTheme(value);
    }
    void applyTheme(GVariant* value) {
        g_autoptr(GVariant) wrapped =
            g_variant_is_of_type(value, G_VARIANT_TYPE_VARIANT) ? g_variant_get_variant(value) : nullptr;
        if (wrapped)
            value = wrapped;
        if (!g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32))
            return;
        const auto scheme = g_variant_get_uint32(value);
        if (scheme > 2 || portalLight == (scheme == 2))
            return;
        portalLight = scheme == 2;
        callbacks.theme(callbacks.context, *portalLight);
    }
};

DesktopLoop::DesktopLoop(DesktopLoopCallbacks callbacks) : state_(std::make_unique<State>(callbacks)) {}
DesktopLoop::~DesktopLoop() {
    disconnect();
    g_main_loop_unref(state_->loop);
}
void DesktopLoop::watchRecorder(std::intptr_t nativeNotification) {
    state_->sample = watchCaptureNotification(
        static_cast<int>(nativeNotification),
        [](gint, GIOCondition, gpointer data) -> gboolean {
            const auto& handlers = static_cast<State*>(data)->callbacks;
            handlers.sample(handlers.context);
            return G_SOURCE_CONTINUE;
        },
        state_.get());
}
void DesktopLoop::armReplay(std::int64_t deadlineUs) {
    if (!state_->replay)
        state_->replay = deadlineSource(
            [](gpointer data) -> gboolean {
                const auto& handlers = static_cast<State*>(data)->callbacks;
                handlers.replay(handlers.context);
                return G_SOURCE_CONTINUE;
            },
            state_.get());
    g_source_set_ready_time(state_->replay, deadlineUs);
}
void DesktopLoop::armAnimation(std::int64_t deadlineUs) {
    if (!state_->animation && deadlineUs >= 0)
        state_->animation = deadlineSource(
            [](gpointer data) -> gboolean {
                const auto& handlers = static_cast<State*>(data)->callbacks;
                handlers.animate(handlers.context);
                return G_SOURCE_CONTINUE;
            },
            state_.get());
    if (state_->animation)
        g_source_set_ready_time(state_->animation, deadlineUs);
}
void DesktopLoop::watchDisplay(SDL_Window* window) {
    const auto props = SDL_GetWindowProperties(window);
    const auto onDisplay = [](gint, GIOCondition condition, gpointer data) -> gboolean {
        const auto& handlers = static_cast<State*>(data)->callbacks;
        handlers.events(handlers.context, (condition & (G_IO_ERR | G_IO_HUP)) != 0);
        return G_SOURCE_CONTINUE;
    };
    if (auto* wayland =
            static_cast<wl_display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr))) {
        state_->display = watchWaylandDisplay(wayland, onDisplay, state_.get());
    } else if (auto* x11 =
                   static_cast<Display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr))) {
        state_->display = g_unix_fd_add(ConnectionNumber(x11), static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP),
                                        onDisplay, state_.get());
    } else {
        state_->display = g_timeout_add(
            50,
            [](gpointer data) -> gboolean {
                const auto& handlers = static_cast<State*>(data)->callbacks;
                handlers.events(handlers.context, false);
                return G_SOURCE_CONTINUE;
            },
            state_.get());
    }
}
void DesktopLoop::watchTheme() {
    constexpr auto flags = static_cast<GDBusProxyFlags>(G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES |
                                                        G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START_AT_CONSTRUCTION);
    auto& state = *state_;
    state.themePortal = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SESSION, flags, nullptr, desktopPortal, portalPath,
                                                      portalSettings, nullptr, nullptr);
    if (!state.themePortal)
        return;
    g_signal_connect(state.themePortal, "g-signal",
                     G_CALLBACK(+[](GDBusProxy*, gchar*, gchar* signal, GVariant* args, gpointer data) {
                         if (std::string_view(signal) != "SettingChanged" ||
                             !g_variant_is_of_type(args, G_VARIANT_TYPE("(ssv)")))
                             return;
                         const char* group;
                         const char* key;
                         g_autoptr(GVariant) value = nullptr;
                         g_variant_get(args, "(&s&sv)", &group, &key, &value);
                         if (std::string_view(group) == portalAppearance && std::string_view(key) == portalColorScheme)
                             static_cast<State*>(data)->applyTheme(value);
                     }),
                     &state);
    g_signal_connect(state.themePortal, "notify::g-name-owner", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
                         auto& state = *static_cast<State*>(data);
                         g_autofree char* owner = g_dbus_proxy_get_name_owner(state.themePortal);
                         if (owner)
                             state.readTheme();
                     }),
                     &state);
    state.readTheme();
}
std::int64_t DesktopLoop::nowUs() {
    return g_get_monotonic_time();
}
bool DesktopLoop::run() {
    if (!state_->quitting)
        g_main_loop_run(state_->loop);
    return true;
}
void DesktopLoop::quit() {
    state_->quitting = true;
    g_main_loop_quit(state_->loop);
}
void DesktopLoop::disconnect() {
    g_clear_object(&state_->themePortal);
    for (auto* source : {&state_->animation, &state_->replay})
        if (*source) {
            g_source_destroy(*source);
            g_source_unref(*source);
            *source = nullptr;
        }
    for (auto* source : {&state_->sample, &state_->display})
        if (*source) {
            g_source_remove(*source);
            *source = 0;
        }
}
} // namespace procglass
