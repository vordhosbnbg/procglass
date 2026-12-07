# 0001. History ownership and desktop lifecycle

Accepted 2026-12-07 for the Linux-first design. [Implementation status and work items](../ROADMAP.md)

A user can notice a burst in the tray, open the window after it ends, and inspect the same interval. The result must survive a hidden window, a slow redraw, and a process exiting. This determines who owns the data.

- **Collection** reads counters and records observation times against a monotonic capture origin. The Linux backend interprets kernel units and counter discontinuities. Other operating systems can supply their own backends later.
- **History** owns bounded, timestamped records. UI selections refer to times and workload identities. Missing data, time outside retention, and unsupported metrics must remain distinguishable from measured zero. The initial CPU history already exposes covered time.
- **Presentation** consumes a consistent view of history. A newer UI notification may supersede an older one while all retained samples remain queryable. The desktop main thread owns SDL events and window operations. Initialize the Vulkan renderer when the user opens a window. A tray-only session can rasterize its icon on the CPU.
- **Detailed capture** has a separate, bounded retention policy. The desktop UI runs as the ordinary user. A future Linux helper may acquire privileged trace events for an armed recording. CPU and GPU clock domains, dropped events, and instrumentation coverage belong to the capture. They determine which claims the timeline can make.

The Linux CPU worker waits on a one-second boot-clock timer and a shutdown descriptor. Each observation carries actual elapsed boot and awake time. The first read establishes a baseline. Missing reads, aggregate counter resets, zero deltas, delays over two seconds, or boot/awake deltas that differ by more than two milliseconds leave a gap. The next valid measurement uses the most recent valid baseline. Time spent suspended advances retention. At most 300 intervals and five minutes are kept.

The worker updates the ring and signals an event descriptor. Notifications can coalesce. The desktop copies the latest bounded snapshot under a short lock, releases the lock, and renders from its own storage. Destruction wakes and joins the worker before closing its descriptors. The replay desktop feeds synthetic counters through the same interval conversion. The renderer and tray transport remain private to the desktop.

The desktop uses a separate monotonic clock to ease the visible time range, layout and colors. Each animation frame queries the same timestamped history as a settled frame. Selection boundaries and workload identities stay in capture coordinates. The desktop schedules extra redraws only while visible motion or an outstanding presentation requires them. The recorder and tray keep their own cadence.
