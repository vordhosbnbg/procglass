#include "app/WindowMove.hpp"
#include "app/TitleBar.hpp"
#include "xdg-shell-client-protocol.h"
#include <SDL3/SDL.h>
#include <X11/Xlib.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <linux/input-event-codes.h>
#include <vector>
#include <wayland-client.h>

namespace procglass {
struct WindowMove::WaylandInput {
    struct Seat {
        WaylandInput& input;
        uint32_t name;
        wl_seat* seat;
        wl_pointer* pointer{};
        bool inside{};
        void releasePointer() {
            if (pointer) {
                if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
                    wl_pointer_release(pointer);
                else
                    wl_pointer_destroy(pointer);
                pointer = nullptr;
            }
        }
        ~Seat() {
            releasePointer();
            if (wl_seat_get_version(seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
                wl_seat_release(seat);
            else
                wl_seat_destroy(seat);
        }
        static void capabilities(void* data, wl_seat* seat, uint32_t caps) {
            auto& s = *static_cast<Seat*>(data);
            if (!(caps & WL_SEAT_CAPABILITY_POINTER)) {
                if (s.input.pressedSeat == seat)
                    s.input.pressedSeat = nullptr;
                s.releasePointer();
                s.inside = false;
                return;
            }
            if (s.pointer)
                return;
            static constexpr auto listener = [] {
                wl_pointer_listener events{};
                events.enter = [](void* data, wl_pointer*, uint32_t, wl_surface* surface, wl_fixed_t, wl_fixed_t) {
                    auto& s = *static_cast<Seat*>(data);
                    s.inside = surface == s.input.surface;
                };
                events.leave = [](void* data, wl_pointer*, uint32_t, wl_surface*) {
                    static_cast<Seat*>(data)->inside = false;
                };
                events.motion = [](void*, wl_pointer*, uint32_t, wl_fixed_t, wl_fixed_t) {};
                events.button = [](void* data, wl_pointer*, uint32_t serial, uint32_t, uint32_t button,
                                   uint32_t state) {
                    auto& s = *static_cast<Seat*>(data);
                    if (button == BTN_LEFT && s.inside && state == WL_POINTER_BUTTON_STATE_PRESSED) {
                        s.input.pressedSeat = s.seat;
                        s.input.serial = serial;
                    }
                };
                events.axis = [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {};
                events.frame = [](void*, wl_pointer*) {};
                events.axis_source = [](void*, wl_pointer*, uint32_t) {};
                events.axis_stop = [](void*, wl_pointer*, uint32_t, uint32_t) {};
                events.axis_discrete = [](void*, wl_pointer*, uint32_t, int32_t) {};
                return events;
            }();
            s.pointer = wl_seat_get_pointer(seat);
            wl_pointer_add_listener(s.pointer, &listener, &s);
        }
    };
    wl_registry* registry;
    wl_surface* surface;
    wl_seat* pressedSeat{};
    uint32_t serial{};
    std::vector<std::unique_ptr<Seat>> seats;

    WaylandInput(wl_display* display, wl_surface* surface)
        : registry(wl_display_get_registry(display)), surface(surface) {
        static constexpr wl_registry_listener listener{
            [](void* data, wl_registry* registry, uint32_t name, const char* type, uint32_t version) {
                if (std::strcmp(type, wl_seat_interface.name))
                    return;
                auto& input = *static_cast<WaylandInput*>(data);
                auto* seat =
                    static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, 5u)));
                auto& item = input.seats.emplace_back(std::make_unique<Seat>(input, name, seat));
                static constexpr wl_seat_listener events{Seat::capabilities, [](void*, wl_seat*, const char*) {}};
                wl_seat_add_listener(seat, &events, item.get());
            },
            [](void* data, wl_registry*, uint32_t name) {
                auto& input = *static_cast<WaylandInput*>(data);
                std::erase_if(input.seats, [&](const auto& seat) {
                    if (seat->name != name)
                        return false;
                    if (input.pressedSeat == seat->seat)
                        input.pressedSeat = nullptr;
                    return true;
                });
            }};
        wl_registry_add_listener(registry, &listener, this);
    }
    ~WaylandInput() {
        seats.clear();
        wl_registry_destroy(registry);
    }
};

WindowMove::WindowMove(SDL_Window* window) : window_(window) {
    auto props = SDL_GetWindowProperties(window);
    x11_ = SDL_HasProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER);
    if (auto* display =
            static_cast<wl_display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr))) {
        auto* surface =
            static_cast<wl_surface*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr));
        if (surface && SDL_HasProperty(props, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_POINTER))
            wayland_ = std::make_unique<WaylandInput>(display, surface);
    }
}
WindowMove::~WindowMove() = default;
bool WindowMove::available() const {
    return bool(wayland_) || x11_;
}

bool WindowMove::handle(const SDL_Event& event, const TitleBar& bar, bool modal) {
    if (modal || event.type == SDL_EVENT_WINDOW_HIDDEN || event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
        (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT)) {
        pressed_ = false;
        return false;
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        int w{}, h{};
        SDL_GetWindowSize(window_, &w, &h);
        if (bar.hit(event.button.x, event.button.y, w, h, SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) !=
            SDL_HITTEST_DRAGGABLE)
            return false;
        if (event.button.button == SDL_BUTTON_RIGHT) {
            SDL_ShowWindowSystemMenu(window_, event.button.x, event.button.y);
            return false;
        }
        if (event.button.button == SDL_BUTTON_LEFT) {
            if (event.button.clicks == 2) {
                pressed_ = false;
                return true;
            }
            start_ = {event.button.x, event.button.y};
            pressed_ = true;
        }
    }
    if (!pressed_ || event.type != SDL_EVENT_MOUSE_MOTION ||
        std::max(std::abs(event.motion.x - start_.x), std::abs(event.motion.y - start_.y)) < 3)
        return false;
    pressed_ = false;
    const auto props = SDL_GetWindowProperties(window_);
    if (wayland_ && wayland_->pressedSeat) {
        auto* top = static_cast<xdg_toplevel*>(
            SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_POINTER, nullptr));
        if (top)
            xdg_toplevel_move(top, wayland_->pressedSeat, wayland_->serial);
    } else if (x11_) {
        auto* d = static_cast<Display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
        const auto window = static_cast<Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
        XEvent move{};
        move.xclient.type = ClientMessage;
        move.xclient.window = window;
        move.xclient.message_type = XInternAtom(d, "_NET_WM_MOVERESIZE", False);
        move.xclient.format = 32;
        Window child{};
        int rootX{}, rootY{};
        XTranslateCoordinates(d, window, DefaultRootWindow(d), event.motion.x, event.motion.y, &rootX, &rootY, &child);
        move.xclient.data.l[0] = rootX;
        move.xclient.data.l[1] = rootY;
        move.xclient.data.l[2] = 8; // _NET_WM_MOVERESIZE_MOVE
        move.xclient.data.l[3] = Button1;
        move.xclient.data.l[4] = 1; // normal application
        XUngrabPointer(d, CurrentTime);
        XSendEvent(d, DefaultRootWindow(d), False, SubstructureRedirectMask | SubstructureNotifyMask, &move);
        XFlush(d);
    }
    return false;
}
} // namespace procglass
