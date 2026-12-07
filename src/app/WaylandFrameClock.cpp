#include "app/WaylandFrameClock.hpp"
#include <SDL3/SDL.h>
#include <cstdint>
#include <wayland-client.h>

namespace procglass {
WaylandFrameClock::~WaylandFrameClock() {
    cancel();
}
void WaylandFrameClock::attach(SDL_Window* window) {
    cancel();
    surface_ = static_cast<wl_surface*>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr));
}
void WaylandFrameClock::request() {
    if (!surface_ || callback_)
        return;
    static constexpr wl_callback_listener listener{[](void* data, wl_callback*, std::uint32_t) {
        auto& self = *static_cast<WaylandFrameClock*>(data);
        self.cancel();
        self.ready_ = true;
    }};
    callback_ = wl_surface_frame(surface_);
    if (callback_ && wl_callback_add_listener(callback_, &listener, this) < 0)
        cancel();
}
void WaylandFrameClock::cancel() {
    if (callback_)
        wl_callback_destroy(std::exchange(callback_, nullptr));
    ready_ = false;
}
} // namespace procglass
