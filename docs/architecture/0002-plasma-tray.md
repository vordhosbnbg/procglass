# 0002. Plasma tray transport and window lifetime

Accepted 2026-12-07 for the Linux desktop. The SDL tray experiment and the comparison measurements are recorded under R-002 in the [roadmap](../ROADMAP.md).

The Plasma backend exports one StatusNotifierItem and a two-action D-Bus menu on the session bus. GIO dispatches panel requests and watcher changes on the desktop main thread. A 32-pixel CPU graph represents 30 seconds in memory. An idle tray waits on the bus and the next sample deadline. SDL video and the Vulkan device are initialized on first open.

If the watcher disappears, ProcGlass opens the window so the user retains access. It registers the same item again when a host returns. Closing the window hides it while a tray host is available. Without a tray host, closing the window exits. The Quit action exits in either mode.

The visible window uses SDL's public native display handle to wake the same event loop for input. Vulkan resources belong to the desktop thread. ProcGlass owns the swapchain and transitions each acquired image in the render pass. Hiding the window preserves the history and its selection and suspends main-window submissions. The collector and history interfaces remain independent of GLib, SDL, and Vulkan.

On Wayland, SDL and the graphics driver share a display connection. Another reader can empty the socket and leave input in SDL's default Wayland queue. ProcGlass prepares a Wayland read before GLib waits. An already queued event makes the source ready immediately. When GLib wakes, the source completes or cancels that read before desktop callbacks enter SDL or Vulkan. Display input, recorder notifications, replay and animation use the same GLib priority so concurrent input and samples can both run in one iteration.
