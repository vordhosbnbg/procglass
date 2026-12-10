# 0002. Plasma tray transport and window lifetime

Accepted 2026-12-07 for the Linux desktop. The SDL tray experiment and the comparison measurements are recorded under R-002 in the [roadmap](../ROADMAP.md).

The Plasma backend exports one StatusNotifierItem per enabled overview graph. Each item has its own session-bus connection so Plasma drops that item when the connection closes. Clicking any item toggles the overview. Every item exposes the same Open and Quit menu actions, and Open always shows the window. Graphs retain their tray identity across reordering and use the persisted resource and device binding. A GPU or VRAM graph bound to the overview selector changes source under the same tray identity. A plain launcher provides Open and Quit when all graph icons are disabled.

GIO dispatches panel requests and watcher changes on the desktop main thread. Each icon holds a 30-second history in native-size bitmaps. Advancing the graph shifts existing columns whole and appends peaks from completed time columns. The tray reads aggregate history from the same resident capture as the overview. The hidden window uses an incremental publication of CPU and the needed hardware history without publishing temperatures, CPU stacks or workload frames. An idle tray waits on the bus and the next sample deadline. SDL video and the Vulkan device initialize on first open.

The tray uses the overview graph palette and recolors completed columns once per effective theme change. The desktop Settings portal supplies the system color scheme while the overview is closed.

Tray tooltips read the latest captured totals and retain compact contributor text. The desktop briefly inspects the collector-owned workload history to prepare the lines and publishes them after releasing the capture lock. Tooltip refreshes share a tray icon notification when both change on the same publication.

If the watcher disappears, ProcGlass opens the window so the user retains access. It registers the enabled items again when a host returns. Closing the window hides it while a tray host is available. Without a tray host, closing the window exits. The Quit action exits in either mode.

The visible window uses SDL's public native display handle to wake the same event loop for input. Vulkan resources belong to the desktop thread. ProcGlass owns the swapchain and transitions each acquired image in the render pass. Hiding the window preserves the history and its selection and suspends main-window submissions. The collector and history interfaces remain independent of GLib, SDL, and Vulkan.

On Wayland, SDL and the graphics driver share a display connection. Another reader can empty the socket and leave input in SDL's default Wayland queue. ProcGlass prepares a Wayland read before GLib waits. An already queued event makes the source ready immediately. When GLib wakes, the source completes or cancels that read before desktop callbacks enter SDL or Vulkan. Display input, recorder notifications, replay and animation use the same GLib priority so concurrent input and samples can both run in one iteration.
