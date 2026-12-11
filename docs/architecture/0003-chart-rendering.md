# 0003. Retain chart geometry in capture time

Accepted 2026-12-07 for the desktop renderer. [Physical renderer comparison](../performance/live-compositor.md)

Hardware publication and display refresh have separate owners. The recorder publishes observations with their capture intervals. The chart model updates bounded spans, joins and extrema from those observations. Vulkan keeps the geometry resident in capture coordinates. Moving the viewport changes the time transform. Sample arrivals, eviction, density changes and device changes can invalidate different portions of the prepared data.

The desktop thread paces motion to the active display. ImGui owns controls, focus and layout. Once a layout settles, chart transforms, ticks, numeric fields and inspection can update independently. Input that changes structure returns to ImGui. A pinned view may sleep while capture continues. Resize, renderer loss and unsupported drawing operations have a path to rebuild from the owned history.

Ship the retained Vulkan path across display backends. On physical KWin, a four-offset DMA-BUF viewport prototype with live updates required two extra raster images, showed quantization at arbitrary times and took longer to display input. A future alternative needs a full-window comparison including sample preparation, overlays, compositor cost and interaction latency.

## Wayland presentation damage

The renderer still submits a complete swapchain image at display cadence. When consecutive retained frames only scroll the same live overview, Vulkan can mark the plots, ruler and capture footer as changed. Layout, input, publication and swapchain changes use full-window damage. The renderer resets its eligibility after unsuccessful presentation or a rebuild, and keeps full-window presentation for unsupported backends and drivers.

The window opts in to letting Vulkan provide Wayland damage while incremental present is available. The pinned SDL callback otherwise emits a full-window request that KWin combines with the Vulkan rectangles. The window-scoped opt-in keeps the SDL EGL viewport workaround available. [Dependency note](../DEPENDENCIES.md) · [Roadmap](../ROADMAP.md)
