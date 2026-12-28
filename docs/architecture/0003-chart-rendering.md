# 0003. Retain chart geometry in capture time

Accepted 2026-12-07 for the desktop renderer. [Physical renderer comparison](../performance/live-compositor.md)

Hardware publication and display refresh have separate owners. The recorder publishes observations with their capture intervals. The chart model updates bounded spans, joins and extrema from those observations. Vulkan keeps the geometry resident in capture coordinates. Moving the viewport changes the time transform. Sample arrivals, eviction, density changes and device changes can invalidate different portions of the prepared data.

The desktop thread paces motion to the active display. ImGui owns controls, focus and layout. Once a layout settles, chart transforms, ticks, numeric fields and inspection can update independently. Input that changes structure returns to ImGui. A pinned view may sleep while capture continues. Resize, renderer loss and unsupported drawing operations have a path to rebuild from the owned history.

Ship the retained Vulkan path across display backends. On physical KWin, a four-offset DMA-BUF viewport prototype with live updates required two extra raster images, showed quantization at arbitrary times and took longer to display input. A future alternative needs a full-window comparison including sample preparation, overlays, compositor cost and interaction latency.

## Wayland presentation damage

The renderer still submits a complete swapchain image at display cadence. When consecutive retained frames only scroll the same live overview, Vulkan can mark the plots, ruler and capture footer as changed. Layout, input, publication and swapchain changes use full-window damage. The renderer resets its eligibility after unsuccessful presentation or a rebuild, and keeps full-window presentation for unsupported backends and drivers.

The window opts in to letting Vulkan provide Wayland damage while incremental present is available. The pinned SDL callback otherwise emits a full-window request that KWin combines with the Vulkan rectangles. The window-scoped opt-in keeps the SDL EGL viewport workaround available. [Dependency note](../DEPENDENCIES.md) · [Roadmap](../ROADMAP.md)

## Reusing stationary pixels

Presentation damage compares consecutive presentations. A swapchain can return an image from several frames ago. The renderer therefore tracks the last layout, numeric revision and moving rectangle separately for each image. The timeline supplies that rectangle only for a settled, uninspected live overview. A changed reading requires one full repaint of each image as it comes back.

On an unclipped, identity-transform Wayland swapchain, [Vulkan preserves the contents of a reacquired image](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html). When its stationary pixels and draw bindings still match, a second cached command buffer redraws the plots and ruler. The pass starts in the presentation layout and limits [attachment initialization](https://docs.vulkan.org/spec/latest/chapters/renderpass.html), clears and draw scissors to the same rectangle. Both command buffers read the same fenced parameters. The renderer falls back to full drawing on unsupported surfaces, layout changes, inspection, fresh recording through ImGui or swapchain recreation. [Measurements and image checks](../performance/intel-vulkan.md#redrawing-only-the-scrolling-region)
