#include "app/WaylandEventSource.hpp"
#include <wayland-client-core.h>

namespace procglass {
namespace {
struct InputSource : GSource {
    wl_display* display;
    GPollFD fd;
    GUnixFDSourceFunc onReady;
    gpointer data;
    bool prepared;
    enum class Dispatch { idle, active, suspended } dispatch;

    void cancelRead() {
        if (prepared) {
            wl_display_cancel_read(display);
            prepared = false;
        }
    }
};

gboolean prepare(GSource* source, gint* timeout) {
    auto& s = *static_cast<InputSource*>(source);
    *timeout = -1;
    s.cancelRead();
    // Match GLib's usual exclusion in a nested loop, including when input
    // arrives during the callback. Suspend polling only on actual re-entry.
    if (s.dispatch != InputSource::Dispatch::idle) {
        if (s.dispatch == InputSource::Dispatch::active) {
            g_source_remove_poll(source, &s.fd);
            s.dispatch = InputSource::Dispatch::suspended;
        }
        return false;
    }
    if (!s.display)
        return false;
    // Another reader (e.g. the cursor or Vulkan driver) can drain the shared socket.
    // Join the read before GLib waits, or dispatch immediately if SDL's queue already has input.
    s.prepared = wl_display_prepare_read(s.display) == 0;
    return !s.prepared;
}
gboolean check(GSource* source) {
    auto& s = *static_cast<InputSource*>(source);
    if (s.dispatch != InputSource::Dispatch::idle)
        return false;
    if (s.prepared && (s.fd.revents & G_IO_IN)) {
        s.prepared = false;
        if (wl_display_read_events(s.display) < 0)
            s.fd.revents |= G_IO_ERR;
    } else
        s.cancelRead();
    return s.fd.revents != 0;
}
gboolean dispatch(GSource* source, GSourceFunc, gpointer) {
    auto& s = *static_cast<InputSource*>(source);
    s.cancelRead();
    s.dispatch = InputSource::Dispatch::active;
    const auto keep = s.onReady(s.fd.fd, static_cast<GIOCondition>(s.fd.revents), s.data);
    if (s.dispatch == InputSource::Dispatch::suspended && keep && !g_source_is_destroyed(source))
        g_source_add_poll(source, &s.fd);
    s.dispatch = InputSource::Dispatch::idle;
    return keep;
}
void finalize(GSource* source) {
    static_cast<InputSource*>(source)->cancelRead();
}

guint watchInput(int fd, wl_display* display, GUnixFDSourceFunc callback, gpointer data) {
    static GSourceFuncs funcs{prepare, check, dispatch, finalize, nullptr, nullptr};
    auto* s = static_cast<InputSource*>(g_source_new(&funcs, sizeof(InputSource)));
    s->display = display;
    s->fd = {fd, G_IO_IN | G_IO_HUP | G_IO_ERR, 0};
    g_source_add_poll(s, &s->fd);
    // GLib otherwise removes and reinserts the poll descriptor around
    // every dispatch, writing twice to its own wakeup descriptor.
    g_source_set_can_recurse(s, true);
    // Share priority with capture, replay and animation so continuous input cannot starve them.
    g_source_set_priority(s, G_PRIORITY_DEFAULT);
    s->onReady = callback;
    s->data = data;
    const auto id = g_source_attach(s, nullptr);
    g_source_unref(s);
    return id;
}
} // namespace

guint watchWaylandDisplay(wl_display* display, GUnixFDSourceFunc callback, gpointer data) {
    return watchInput(wl_display_get_fd(display), display, callback, data);
}
guint watchCaptureNotification(int fd, GUnixFDSourceFunc callback, gpointer data) {
    return watchInput(fd, nullptr, callback, data);
}
} // namespace procglass
