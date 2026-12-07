#pragma once
#include <glib-unix.h>

struct wl_display;
namespace procglass {
guint watchWaylandDisplay(wl_display* display, GUnixFDSourceFunc callback, gpointer data);
}
