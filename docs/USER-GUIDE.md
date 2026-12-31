# Using ProcGlass

The timeline controls work on Linux and Windows 11 x64. See the [Windows quick start](WINDOWS.md) for the portable ZIP, driver support and capture limits. Replay uses a synthetic workload and can show metrics that the live machine cannot supply.

## Start and use the tray

Run `procglass` to capture your system or `procglass --tray-replay` to explore a built-in example workload. On a desktop with a system tray, ProcGlass defaults to starting there and returning there on close. Click any ProcGlass icon to show or hide the window. **Quit** exits the app. **Start minimized in tray** and **Minimize to tray on close** are independent settings. Without a tray host, ProcGlass opens a window and closing it exits.

Each tray graph shows the last 30 seconds. Hover for the latest reading and up to three recorded contributors. Click the pushpin beside a chart name to show or hide that graph in the tray. A highlighted pin means the graph is visible. ProcGlass remembers the choice for each device. A GPU or VRAM tray graph following the adapter selector switches with the overview. A plain launcher icon gives access to Open and Quit when all tray graphs are off.

Window rendering stops when minimized or closed to the tray. On KWin 6.8.4 a fully covered window can still render because the compositor can report it as visible.

### Tray sizing

The tray uses the same graph backgrounds and resource colors as the window. Each column advances in whole-pixel steps and shows the peak reading for its time interval. A one-pixel outline follows the tops and vertical steps between readings, with a muted fill below. A measured zero shows as a one-pixel baseline. Unavailable readings break the outline and leave a gap.

CPU and GPU show utilization. [Intel integrated graphics](#intel-integrated-graphics-on-linux) can show the GPU clock instead. RAM and VRAM show the fraction of capacity used. Intel GPU RAM shows the sum of visible client readings on a logarithmic scale. Disk and Network combine both directions on a fixed logarithmic throughput scale.

Windows receives 32 × 32 icons in the notification area. Launching the executable again brings back the existing timeline. On Linux, ProcGlass supplies a 64 × 64 bitmap by default. To match another panel's physical slot, set `PROCGLASS_TRAY_PIXELS` to its physical width in pixels (16–128) before launching.

## Explore the timeline

ProcGlass retains five minutes of hardware and workload observations. Hover to inspect a point, click to pin it, or drag across a plot to select an interval. The time ruler shows the inspected timestamp in seconds since capture began. Scroll or drag with the middle mouse button to go back in time. Hold **Ctrl** while scrolling to zoom around the pointer from one second to five minutes.

The broadcast icon in the title bar lights up when **Follow live** is on. Click it to pause scrolling while capture continues. Click again to return to the latest data at the same zoom. With animations on, the live edge trails capture by about one sample interval.

The **Interval** view reports CPU work in core-seconds, integrates throughput into bytes, and shows memory at the start, peak, end, and net change. The resource selector keeps the time range while switching charts. **Compare previous interval** compares the immediately preceding range of the same length. Partial coverage is labeled with the observed duration. A pinned instant shows the bounds of its recorded sample.

The **Contributors** view ranks the work recorded in a selected range. Open a contributor to see its resource tracks. Use the member selector to inspect individual process lifetimes within a job. **Observed workloads** shows recorded processes and missed rows. Windows uses [observed parent lifetimes](WINDOWS.md) to group jobs and keeps the original ancestry when a parent exits.

On Linux, **Observed workloads** can filter a captured scan by executable, PID, or unit and shows the recorded command and ancestry. Service counters can include work from a process that started and exited between scans. [Capture cost and coverage](performance/attribution.md)

**Settings → Hover contributors** sets the maximum number of contributors per list in the timeline and tray, from zero to three.

On Linux, the CPU chart and tray rank jobs by their combined CPU use. Each row shows the path from the job root to its busiest process in that scan. For example, `bash → cmake → ninja → clang++` means that `clang++` used the most CPU in the job. The chart shows the root PID and the job total in cores. The tray shows the job's percentage of total machine capacity. Long paths use `…` to keep both ends visible.

With the Linux [BPF helper](BPF-COLLECTOR.md#device-io-counters), **Disk** and **Network** also show job paths in the chart and tray. Each device picks its own busiest worker. Hover for the combined rate in that scan or select a range and open **Contributors** for bytes by job.

- **Disk** counts submitted reads and writes. A kernel worker may flush an application's buffered writes. A partition and its parent disk can show the same submission.
- **Network** counts TCP and UDP payload sent and received on the selected interface. Headers, retransmissions and traffic outside these socket paths can make the interface total different.

If these counters are unavailable, Disk can still show services and scopes where Linux provides per-device cgroup accounting. Network then shows interface totals alone. **Partial process coverage** means some activity could not be assigned or retained.

On Linux, hover the upper **RAM** plot to rank jobs by resident memory (RSS). Hover the purple **Swap** band just above **System stall** to rank them by swapped memory. The band uses its own swap capacity scale and disappears for periods without configured swap. Selecting either plot opens that ranking in **Contributors**. Switch between **RSS** and **Swap** to compare the same interval. Both columns show means over observed time. The tray ranks by RSS.

Open a job in **Contributors** to see RSS and swap as separate lines on the same byte scale. The headline stays on RSS. Hover over the job's RAM plot for the top members by the selected ranking. Choose a member to see its own history. A gap means the reading was unavailable.

Process swap covers private anonymous pages. Shared memory and unobserved processes can leave a difference from system swap. The updated [BPF helper](BPF-COLLECTOR.md) estimates process swap. Older helpers leave the reading unavailable. Use `--workloads` for the slower procfs readings.

Windows ranks RAM by the sum of observed working sets per job. Both working sets and RSS can count shared pages more than once. On Windows, the [GPU and VRAM tooltips](WINDOWS.md) rank each process's busiest engine and dedicated video memory separately. On supported Linux NVIDIA drivers, GPU uses timestamped per-process utilization and VRAM uses a separate client memory snapshot.

The hover overlay marks the observed contributor interval. The latest BPF CPU, GPU, and VRAM contributor readings can extend to the visible edge until another observation or a recorded gap arrives. Missing contributor data leaves gaps unshaded.

### Keyboard controls

| Key | Action |
| --- | --- |
| **Ctrl+Q** | Quit the app, including tray recording. |
| **F6** | Focus the hardware timeline. |
| **Space** | Pin the latest visible instant or clear a selection. |
| **Left / Right** | Move the pin by one second. Hold **Shift** to extend a selection. |
| **Up / Down** | Change the selected resource. |
| **Z** | Switch between 30 seconds and five minutes. |
| **Page Up / Down** | Pan through history. |
| **End** | Resume following live data. |
| **Tab** | Move through the inspectors. |
| **Enter / Backspace** | Open a contributor or its member selector, or return to the contributor list. |
| **Ctrl+T** | Switch between light and dark. |
| **F10** | Focus **Follow live** in the title bar. Use **Tab** to move between controls and **Enter** to activate one. |

## Choose graphs and appearance

Click the **Edit graphs** pencil in the title bar. The charts stay visible and keep following live or showing the history you paused on. Drag a chart or its six-dot handle up or down. The chart follows your pointer. Other rows slide aside to show where it will land, or move instantly if **Animate transitions** is off. Hold near the top or bottom to scroll through a long layout. Release to save the order or press **Escape** to cancel the drag.

Use **+** in the title bar to add a graph and **−** on a row to remove it. Bind GPU and VRAM rows to a named adapter or to the **GPU adapter selector** to switch between captured adapters. Click the pencil again or press **Escape** to finish editing and resume inspection. With **Animate transitions** enabled, the controls fade in and out and the charts resize smoothly as rows appear or disappear. Changes to device tracking take effect immediately, and capture continues while the window is closed to the tray.

**Stack CPU by core** shows contributions from each logical CPU. Hover a band for its CPU number and utilization. A zoomed-out column uses one simultaneous peak measurement. **Peak labels** and **Temperature peak labels** independently mark zero to three peaks per plot. Both default to one. On the NVIDIA counter graph, Execution and DRAM BW each get the full activity label count. A flat summit gets one label at its first sample. Activity peaks on different scales rank by the fraction of each series’ axis.

The settings gear opens theme, scaling, motion, and sampling controls. The app follows the desktop color scheme by default. **Theme** overrides it for the current session. **UI scale** sizes layout and text together, and **Font scale** adjusts Inter and Hack independently of the layout. Their 100% setting follows the desktop-derived size. **Animate transitions** applies to chart navigation, Settings, appearance, and inspection. Drag the title bar to move the window or double-click it to maximize or restore.

## What the graphs measure

| Chart | Reading |
| --- | --- |
| **CPU** | Utilization across the machine. The optional stacked view shows the contribution of each logical CPU. |
| **RAM** | Used physical RAM is total minus available RAM. Linux also shows anonymous resident pages. The interval view also reports available RAM. |
| **GPU** | Execution and DRAM bandwidth with active [NVIDIA counters](#nvidia-performance-counters). On [Intel integrated graphics](#intel-integrated-graphics-on-linux), the busiest measured engine or clock frequency. Otherwise, device-wide busy time from the driver. NVML and Linux `gpu_busy_percent` readings can update more slowly than the sampling interval. |
| **VRAM** | Used video memory and reported capacity. NVIDIA includes the driver’s framebuffer reservation. On Linux, AMD reports the driver-exposed VRAM pool, including an integrated adapter’s carve-out where available. Shared system-memory allocations are excluded. Capacity and usage can be unavailable independently. |
| **Disk / Network** | Read and write or receive and transmit rates for the named drive or interface. The headline combines both directions. |

On Windows, pin a sample or drag a range and open **Interval**. The CPU row reports threads waiting to run. RAM reports whether Windows signaled low physical memory. Disk reports the selected drive's outstanding requests, including those being serviced. A peak counts the largest observed queue, and **Yes** means at least one sampled low-memory signal. These measurements do not establish how long tasks waited. [Diagnostic coverage](performance/windows.md#windows-diagnostics)

On Linux, the RAM tray tooltip shows swap used and capacity when swap is enabled. Pin a sample or open **Interval** for swap usage and swap-in and swap-out rates. Drag a range to compare the start, peak, end and net change, and the mean rates over observed time. Swap can remain occupied long after paging activity stops. Rates count pages moved in each direction in bytes per second, including memory-backed swap. They do not measure physical disk throughput.

On Linux, the CPU, RAM, and Disk rows also show a system stall band. It measures the share of time at least one task was waiting for CPU, memory, or I/O respectively, on a separate 0–100% scale. Missing measurements leave gaps. An interval summary weights readings by observed duration, including only the overlapping part of a reading when a selection cuts it short.

On Windows, startup discovery prefers the system disk and an active hardware interface. Restart ProcGlass to discover newly attached devices. On Linux, disk and network defaults select the first physical whole disk and physical interface in lexical order. Set `PROCGLASS_DISK` or `PROCGLASS_INTERFACE` before launch to look at a particular partition, virtual device, or interface. ProcGlass discovers up to 16 supported graphics adapters at startup. The GPU adapter selector keeps the recorded time range when you switch adapters. Suspended GPUs and unavailable counters leave gaps. [NVIDIA utilization](https://docs.nvidia.com/deploy/nvml-api/latest/api/structnvmlUtilization__t.html) · [NVIDIA memory accounting](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlDeviceQueries.html) · [AMDGPU utilization](https://docs.kernel.org/gpu/amdgpu/thermal.html) · [AMDGPU memory counters](https://docs.kernel.org/gpu/amdgpu/driver-misc.html)

### Temperature on Linux

Supported temperature sensors appear as a thin translucent line on a fixed 0–120 °C scale. The live plot extends the latest valid reading to the visible edge. The interval inspector reports the highest recorded temperature in the selected range.

On Windows, the GPU chart samples the NVML sensor on the selected NVIDIA adapter at most once per second. CPU and disk temperatures are unavailable. [Windows sensor qualification](performance/windows.md#windows-diagnostics)

On Linux, CPU and GPU temperatures follow the hardware interval. Intel CPU uses the `x86_pkg_temp` thermal zones with a `coretemp` fallback. AMD CPU uses `k10temp`. NVIDIA prefers NVML's fractional-degree field and can fall back to its whole-degree API. AMD GPU uses hwmon. Disk temperature uses the selected drive's NVMe composite or ATA `drivetemp` sensor at most once a second. ProcGlass queries ATA after observed I/O to limit interference with standby. A background worker reads drive temperatures. A slow sensor can leave a gap in the temperature line while hardware sampling continues. [Linux hwmon](https://docs.kernel.org/hwmon/sysfs-interface.html) · [ATA drive temperature](https://docs.kernel.org/hwmon/drivetemp.html)

## Sampling and workload capture

**Hardware sampling interval** defaults to 0.1 seconds and applies to the timeline and tray. It steps by tenths through one second and by whole seconds up to ten. On supported Linux NVIDIA devices, per-process GPU utilization updates every second and per-process VRAM snapshots every two seconds. Utilization keeps the driver’s observation times.

Windows samples process CPU and working sets every 500 ms by default. Launch with `--workloads-100ms` to see more short bursts at a higher [CPU and memory cost](performance/windows.md#windows-process-cadence). The hardware sampling slider leaves this interval unchanged. A protected process may be inaccessible, and a short-lived worker can finish between observations. Use `--no-workloads` for hardware-only recording. Start a new session to change the capture mode.

On Linux with the BPF helper available, ProcGlass requests process CPU, cgroup membership, and supported RSS and swap counters every 100 ms. Service counters update every 500 ms. Without the helper, process and service scans run every four seconds. Use `--workloads` to force procfs or `--no-workloads` to record hardware alone. **Settings → Workload capture** shows the active source, process sampling interval, and any collector failure. [Collector setup and fallback](BPF-COLLECTOR.md#systemd-deployment)

## Intel integrated graphics on Linux

On a supported i915 adapter the GPU graph and tray follow **Engine max**, the highest measured busy percentage among render/compute, copy, video and video enhancement. The engines can overlap. Hover or pin the chart to see separate readings. Drag over an interval to compare means, peaks and time spent in RC6 sleep. Graphics traffic measures aggregate requests at the memory controller in bytes per second. GPU power is average watts from the GPU energy counter. All use the hardware sampling interval.

ProcGlass first tries the performance events your account can open. When the desktop cannot read any engine counters, normal startup and `--workloads-bpf` automatically try the [Linux helper](BPF-COLLECTOR.md#integrated-intel-gpu-events). The Arch package includes it. For a source build, [build and start the matching helper](BPF-COLLECTOR.md#manual-development-launch). The GPU row can switch to **Engine max** as soon as the helper starts. Removing that row stops requesting the counters. Explicit procfs, CPU-only, experimental scheduler and `--no-workloads` modes use local GPU access.

On the [tested HD 4600](performance/intel-haswell.md#idle-i915-timer-interrupts), starting engine capture while the GPU was idle could trigger 200 timer interrupts per second until the next graphics workload finished. A longer sampling interval had no effect. If you only need memory usage, use [Edit graphs](#choose-graphs-and-appearance) to remove the **GPU** row and keep **GPU RAM**. Unpinning the tray icon alone keeps the graph recording.

With an older or unavailable helper, the desktop keeps collecting local readings. Losing the connection breaks the performance counter baseline. Reconnection starts a new one. When engine access is unavailable the GPU chart shows **Clock** in MHz. The tray scales it to the hardware maximum. RC6 is the fraction of time asleep. Neither reading estimates engine utilization. Runtime-suspended devices skip clock and sleep reads. Missing or invalid observations leave gaps.

With workload capture on, the memory row changes from VRAM to **GPU RAM**. **Client sum** adds the resident system-memory buffers reported by accessible DRM clients on that adapter. One client with multiple open descriptors counts once. Different clients may share buffers, and some processes are inaccessible. Use this chart to spot changes in client residency. It cannot tell you the number of unique physical bytes or a dedicated memory capacity.

Client scans run every two seconds in fast modes and every four seconds with ordinary procfs capture. With a compatible [Linux helper](BPF-COLLECTOR.md#drm-client-discovery), the desktop can check only processes with open graphics devices. Otherwise it searches all accessible processes. Hover for the process breakdown and observation time. Names need matching process lifetimes on both sides of the scan, so the first snapshots can contain unresolved clients. If a single client is shared across processes its bytes remain unattributed. Removing the memory chart or using `--no-workloads` stops these scans.

In the [Intel HD Graphics 4600 test](performance/intel-haswell.md#socket-activated-helper), the helper’s existing `CAP_PERFMON` covered engines, graphics traffic and power. The desktop runs as your normal user. ProcGlass never requests elevation or changes kernel settings. This path targets the single-GT integrated i915 adapter at `0000:00:02.0`. Other generations are unverified. Xe and detailed hardware profiling are unsupported.

## NVIDIA performance counters

**Settings → NVIDIA performance counters** defaults to on for live Linux capture. When active, the GPU graph shows **Execution** and **DRAM BW** at 100 ms resolution. Execution divides executed thread instructions per second by the validated peak rate. DRAM BW compares device memory traffic to peak memory bandwidth. The tray graph shows execution. The interval inspector keeps ordinary busy time separate.

Hover the GPU graph or its tray icon to see two independent rankings. **Execution** ranks processes by sampled streaming multiprocessor (SM) activity. **DRAM BW** ranks them by sampled memory activity. For example, a limit of two can show two processes under each heading. VRAM ranks the amount of memory held separately.

These rankings use [NVML process samples](https://docs.nvidia.com/deploy/nvml-api/latest/api/structnvmlProcessUtilizationSample__t.html). The timeline shows the driver’s observation time. The percentages describe activity during that sample and need not add up to either 100 ms device reading. A missing activity reading leaves the other ranking available.

[Linux x86-64 builds](BUILDING.md#linux-nvidia-performance-counters) support Ampere GA102, GA104, GA106 and GA107. Only an RTX 3080 Ti with driver 620.85.02 has been tested live on Linux. Other boards and drivers are experimental. The recorder profiles one tracked GPU at a time. To target a specific adapter, track its GPU chart alone. Unsupported devices, missing counter permission or a busy profiler leave ordinary GPU readings available. Settings shows whether the session is active.

The hardware slider controls the normal charts and display cadence. The profiler keeps its fixed 100 ms resolution even at longer intervals. An active session reserves the GPU profiler. The original RTX 3080 Ti test measured about 6.7 W of additional idle board power. Turn it off to release the profiler immediately, including while recording to the tray. Removing the GPU graph also releases it. No driver permission changes are made.

If a running Linux session stops, ProcGlass shows ordinary GPU busy time while it retries the same adapter. The first retry is after one second. Repeated failures double the delay up to one minute. Execution and DRAM BW return with the first complete interval, leaving a gap for the interruption. Turning counters off or removing the GPU chart cancels retries. If another profiler blocked the initial startup, toggle the setting off and on after it exits.
