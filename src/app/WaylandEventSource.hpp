#pragma once
#include <glib-unix.h>

struct wl_display;
namespace procglass {
guint watchWaylandDisplay(wl_display* display, GUnixFDSourceFunc callback, gpointer data);
guint watchCaptureNotification(int fd, GUnixFDSourceFunc callback, gpointer data);
} // namespace procglass
