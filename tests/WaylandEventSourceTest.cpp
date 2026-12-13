#include "app/WaylandEventSource.hpp"
#include <cstdio>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-server-core.h>

namespace {
struct Fixture {
    wl_display* server{wl_display_create()};
    wl_display* client{};
    guint source{};
    int replies{}, dispatches{};
    bool disconnected{}, enterNestedLoop{}, deferred{};
    ~Fixture() {
        if (source)
            g_source_remove(source);
        if (client)
            wl_display_disconnect(client);
        if (server) {
            wl_display_destroy_clients(server);
            wl_display_destroy(server);
        }
    }
    bool initialize() {
        int fds[2];
        if (!server || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) < 0)
            return false;
        client = wl_display_connect_to_fd(fds[0]);
        if (!wl_client_create(server, fds[1]) || !client)
            return false;
        source = procglass::watchWaylandDisplay(
            client,
            [](int, GIOCondition condition, gpointer data) -> gboolean {
                auto& f = *static_cast<Fixture*>(data);
                ++f.dispatches;
                f.disconnected = condition & (G_IO_ERR | G_IO_HUP);
                if (!f.disconnected)
                    wl_display_dispatch_pending(f.client);
                if (f.enterNestedLoop) {
                    f.enterNestedLoop = false;
                    const auto before = f.dispatches;
                    // Queue input during dispatch. A nested context must neither
                    // drain it nor repeatedly report a ready display descriptor.
                    f.deferred = f.sendReply() && !g_main_context_iteration(nullptr, false) &&
                                 !g_main_context_iteration(nullptr, false) && f.dispatches == before;
                }
                return G_SOURCE_CONTINUE;
            },
            this);
        return source != 0;
    }
    bool sendReply() {
        static constexpr wl_callback_listener listener{[](void* data, wl_callback* cb, uint32_t) {
            ++static_cast<Fixture*>(data)->replies;
            wl_callback_destroy(cb);
        }};
        auto* cb = wl_display_sync(client);
        if (!cb || wl_callback_add_listener(cb, &listener, this) < 0 || wl_display_flush(client) < 0 ||
            wl_event_loop_dispatch(wl_display_get_event_loop(server), 0) < 0)
            return false;
        wl_display_flush_clients(server);
        return true;
    }
};
} // namespace

int main() {
    Fixture f;
    if (!f.initialize() || !f.sendReply() || !g_main_context_iteration(nullptr, false) || f.replies != 1)
        return 1;
    // A different queue reader drains the socket, leaving our reply queued on the display.
    if (!f.sendReply() || wl_display_prepare_read(f.client) < 0 || wl_display_read_events(f.client) < 0)
        return 1;
    pollfd fd{wl_display_get_fd(f.client), POLLIN, 0};
    if (poll(&fd, 1, 0) != 0 || !g_main_context_iteration(nullptr, false) || f.replies != 2) {
        std::fputs("Queued Wayland input needs another wakeup\n", stderr);
        return 1;
    }
    if (g_main_context_iteration(nullptr, false) || f.dispatches != 2)
        return 1;
    // Keep display input and a recorder-style descriptor ready on every iteration.
    const int sampleFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (sampleFd < 0)
        return 1;
    int samples = 0;
    const auto sampleSource = procglass::watchCaptureNotification(
        sampleFd,
        [](int fd, GIOCondition, gpointer data) -> gboolean {
            eventfd_t count;
            if (eventfd_read(fd, &count) == 0)
                ++*static_cast<int*>(data);
            return G_SOURCE_CONTINUE;
        },
        &samples);
    for (int i = 1; i <= 5; ++i) {
        if (eventfd_write(sampleFd, 1) != 0 || !f.sendReply() || !g_main_context_iteration(nullptr, false) ||
            f.replies != 2 + i || samples != i) {
            std::fputs("Concurrent Wayland input delayed a sample notification\n", stderr);
            return 1;
        }
    }
    g_source_remove(sampleSource);
    close(sampleFd);
    f.enterNestedLoop = true;
    const auto previous = f.replies;
    if (!f.sendReply() || !g_main_context_iteration(nullptr, false) || !f.deferred || f.replies != previous + 1 ||
        !g_main_context_iteration(nullptr, false) || f.replies != previous + 2 ||
        g_main_context_iteration(nullptr, false)) {
        std::fputs("Nested dispatch consumed or lost Wayland input\n", stderr);
        return 1;
    }
    wl_display_destroy_clients(f.server);
    return g_main_context_iteration(nullptr, false) && f.disconnected ? 0 : 1;
}
