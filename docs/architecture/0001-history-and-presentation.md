# 0001. History ownership and desktop lifecycle

Accepted 2026-12-07 for the Linux-first design. [Implementation status and work items](../ROADMAP.md)

A user can notice a burst in the tray, open the window after it ends, and inspect the same interval. The result must survive a hidden window, a slow redraw, and a process exiting. This determines who owns the data.

- **Collection** reads counters and records observation times against a monotonic capture origin. The Linux backend interprets kernel units and counter discontinuities. Other operating systems can supply their own backends later.
- **History** owns bounded, timestamped records. UI selections refer to times and workload identities. Missing data, time outside retention, and unsupported metrics must remain distinguishable from measured zero. The initial CPU history already exposes covered time.
- **Presentation** consumes a consistent view of history. A newer UI notification may supersede an older one while all retained samples remain queryable. The desktop main thread owns SDL events and window operations. Initialize the Vulkan renderer when the user opens a window. A tray-only session can rasterize its icon on the CPU.
- **Detailed capture** has a separate, bounded retention policy. The desktop UI runs as the ordinary user. A future Linux helper may acquire privileged trace events for an armed recording. CPU and GPU clock domains, dropped events, and instrumentation coverage belong to the capture. They determine which claims the timeline can make.

The first implementation is single-threaded and headless. Add publication and wakeup mechanisms alongside the resident collector, with a test that deliberately delays rendering. Keep the rendering API and tray transport private to the desktop side.
