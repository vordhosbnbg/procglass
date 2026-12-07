#include "app/WaylandEventSource.hpp"
#include <wayland-client-core.h>

namespace procglass {
namespace {
struct DisplaySource : GSource {
    wl_display* display;
    GPollFD fd;
    GUnixFDSourceFunc onDisplay;
    gpointer data;
    bool prepared;

    void cancelRead() {
        if (prepared) {
            wl_display_cancel_read(display);
            prepared = false;
        }
    }
};

gboolean prepare(GSource* source, gint* timeout) {
    auto& s = *static_cast<DisplaySource*>(source);
    *timeout = -1;
    s.cancelRead();
    // Another reader (e.g. the cursor or Vulkan driver) can drain the shared socket.
    // Join the read before GLib waits, or dispatch immediately if SDL's queue already has input.
    s.prepared = wl_display_prepare_read(s.display) == 0;
    return !s.prepared;
}
gboolean check(GSource* source) {
    auto& s = *static_cast<DisplaySource*>(source);
    if (s.prepared && (s.fd.revents & G_IO_IN)) {
        s.prepared = false;
        if (wl_display_read_events(s.display) < 0)
            s.fd.revents |= G_IO_ERR;
    } else
        s.cancelRead();
    return s.fd.revents != 0;
}
gboolean dispatch(GSource* source, GSourceFunc, gpointer) {
    auto& s = *static_cast<DisplaySource*>(source);
    s.cancelRead();
    return s.onDisplay(s.fd.fd, static_cast<GIOCondition>(s.fd.revents), s.data);
}
void finalize(GSource* source) {
    static_cast<DisplaySource*>(source)->cancelRead();
}
} // namespace

guint watchWaylandDisplay(wl_display* display, GUnixFDSourceFunc callback, gpointer data) {
    static GSourceFuncs funcs{prepare, check, dispatch, finalize, nullptr, nullptr};
    auto* s = static_cast<DisplaySource*>(g_source_new(&funcs, sizeof(DisplaySource)));
    s->display = display;
    s->fd = {wl_display_get_fd(display), G_IO_IN | G_IO_HUP | G_IO_ERR, 0};
    g_source_add_poll(s, &s->fd);
    // Share priority with capture, replay and animation so continuous input cannot starve them.
    g_source_set_priority(s, G_PRIORITY_DEFAULT);
    s->onDisplay = callback;
    s->data = data;
    const auto id = g_source_attach(s, nullptr);
    g_source_unref(s);
    return id;
}
} // namespace procglass
