#include "app/PresentationTrace.hpp"
#include "presentation-time-client-protocol.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace procglass {
void PresentationTrace::Pending::reset() {
    if (feedback)
        wp_presentation_feedback_destroy(feedback);
    feedback = nullptr;
}

PresentationTrace::PresentationTrace(SDL_Window* window) {
    const auto props = SDL_GetWindowProperties(window);
    auto* display =
        static_cast<wl_display*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr));
    surface_ =
        static_cast<wl_surface*>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr));
    if (!display || !surface_)
        return;
    static constexpr wl_registry_listener globals{
        [](void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
            auto& self = *static_cast<PresentationTrace*>(data);
            if (!self.presentation_ && std::strcmp(interface, wp_presentation_interface.name) == 0) {
                self.presentation_ =
                    static_cast<wp_presentation*>(wl_registry_bind(registry, name, &wp_presentation_interface, 1));
                static constexpr wp_presentation_listener clock{[](void*, wp_presentation*, uint32_t id) {
                    std::fprintf(stderr, "procglass presentation_clock id=%u\n", id);
                }};
                if (self.presentation_)
                    wp_presentation_add_listener(self.presentation_, &clock, nullptr);
            }
        },
        [](void*, wl_registry*, uint32_t) {}};
    registry_ = wl_display_get_registry(display);
    if (registry_)
        wl_registry_add_listener(registry_, &globals, this);
}

PresentationTrace::~PresentationTrace() {
    for (auto& pending : pending_)
        pending.reset();
    if (presentation_)
        wp_presentation_destroy(presentation_);
    if (registry_)
        wl_registry_destroy(registry_);
}

void PresentationTrace::request(std::int64_t paintUs) {
    if (!presentation_)
        return;
    auto pending = std::ranges::find(pending_, nullptr, &Pending::feedback);
    if (pending == pending_.end()) {
        std::fprintf(stderr, "procglass feedback_skipped paint_us=%" PRId64 "\n", paintUs);
        return;
    }
    pending->feedback = wp_presentation_feedback(presentation_, surface_);
    if (!pending->feedback)
        return;
    pending->paintUs = paintUs;
    static constexpr wp_presentation_feedback_listener listener{
        [](void*, struct wp_presentation_feedback*, wl_output*) {},
        [](void* data, struct wp_presentation_feedback*, uint32_t hi, uint32_t lo, uint32_t ns, uint32_t refresh,
           uint32_t seqHi, uint32_t seqLo, uint32_t flags) {
            auto& item = *static_cast<Pending*>(data);
            const auto timeNs = ((std::uint64_t{hi} << 32) | lo) * UINT64_C(1000000000) + ns;
            std::fprintf(stderr,
                         "procglass presented paint_us=%" PRId64 " presented_ns=%" PRIu64
                         " refresh_ns=%u sequence=%" PRIu64 " flags=%u\n",
                         item.paintUs, timeNs, refresh, (std::uint64_t{seqHi} << 32) | seqLo, flags);
            item.reset();
        },
        [](void* data, struct wp_presentation_feedback*) {
            auto& item = *static_cast<Pending*>(data);
            std::fprintf(stderr, "procglass discarded paint_us=%" PRId64 "\n", item.paintUs);
            item.reset();
        }};
    wp_presentation_feedback_add_listener(pending->feedback, &listener, &*pending);
}

void PresentationTrace::cancel(std::int64_t paintUs) {
    for (auto& item : pending_)
        if (item.feedback && item.paintUs == paintUs)
            item.reset();
}
} // namespace procglass
