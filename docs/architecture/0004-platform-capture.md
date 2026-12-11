# 0004. Share capture semantics across operating systems

Accepted 2026-12-11 for native Windows support. [Roadmap](../ROADMAP.md)

Keep the existing SDL3, Dear ImGui and Vulkan presentation. Each operating system owns device discovery, counter reads, native waits, notifications and desktop integration. The portable capture library owns counter conversion, suspend and reset gaps, retention, replay and owned publication. The history library remains independent of OS APIs and desktop dependencies.

Extract these boundaries in buildable increments. First move hardware conversion and deterministic hardware replay out of the Linux library. Preserve existing Linux counter units during that move. Before a second live backend consumes the interface, make units explicit and support independently unavailable memory fields. Platform counters must retain their observed scope; process I/O cannot stand in for physical disk attribution.

The shared transfer boundary uses cumulative bytes. Linux readers convert their 512-byte sectors with overflow checks; replay retains its original sector quantization while publishing bytes. An absent anonymous-residency field leaves that metric uncovered while total and available physical RAM remain usable. This field is optional because the corresponding Windows physical-memory query does not measure Linux anonymous residency.

Windows physical-disk transfers use the language-neutral PDH PhysicalDisk byte counters. Bind each retained disk to its PnP instance, validate the device number before and after consuming a batch, and break continuity when rebinding. Interface identities use GUIDs and resolve current LUIDs for IP Helper cumulative octets. Discovery retains at most 32 of each device type; unavailable and omitted devices remain explicit. Newly attached devices outside the startup catalog require a future discovery refresh. Do not equate per-process file I/O with these physical-disk counters or manage driver disk-performance enablement directly.

Use a capture clock that distinguishes elapsed time including suspend from time awake. Preserve gaps, actual observation times and retention across suspend. Publishing copies into reader-owned storage; a delayed reader must remain independent of ring reuse. Coalesce notifications rather than queueing snapshots, and join workers before releasing their resources.

Expose collection capabilities and measured coverage separately from values. Unavailable data stays unmeasured, including inaccessible process counters and unsupported GPU or temperature sources. Generalize workload identity and grouping before exposing Windows process contributors. Windows services and job objects do not inherit Linux cgroup accounting semantics.

Process observations may carry explicit lane boundaries. The shared attribution engine preserves its POSIX grouping policy for Linux and replay. Windows samples independent process lanes with limited query and synchronization rights. A process handle pins each observed lifetime through the counter and metadata queries. Process-start keys are scoped to a capture. Windows uses creation time to distinguish reused PIDs and only reads the image on discovery. Store Windows executable paths as UTF-8 with forward separators so portable labels retain native filenames. Report protected or missed processes and unavailable working sets. Process ancestry, command lines and disk attribution remain unmeasured by this source.

Keep platform event handling and tray transports behind desktop interfaces. Linux retains its measured readiness-driven Plasma transport. Qualify the pinned SDL Windows tray backend with replay before introducing another implementation. Main-window rendering remains lazy and stops while hidden. Reuse bounded buffers and measure tray-only collection, memory and wakeups as well as visible rendering.

Initial Windows qualification targets Windows 11 x64. Live CPU, RAM, disk, network and process CPU/RAM are required. GPU/VRAM are capability-driven and require source-specific fidelity checks. Detailed tracing remains a separately bounded optional recorder with explicit loss and permissions; ordinary monitoring must work without it.

Keep display-free UI fixtures independently buildable through `PROCGLASS_BUILD_UI`. Windows builds font compression/decompression from a pinned Zstandard submodule and rasterizes the checked-in SVG through a native software-rendering host tool. Linux retains its current system tools. Asset generation does not initialize the desktop renderer or change its lazy-device lifecycle.
