# ProcGlass on Windows

On Windows 11 x64, run the MSI to install ProcGlass for your account. Open ProcGlass from the Start menu. Setup places the files under `%LOCALAPPDATA%\Programs\ProcGlass`. The optional **Launch at sign-in** feature is off by default. To remove the installation, use Windows Settings → Apps → Installed apps.

For portable use, extract the ZIP and open `procglass.exe`. Both versions use a Vulkan-capable graphics driver for the timeline. ProcGlass runs as your user and starts recording as soon as it launches.

Run a newer MSI to upgrade. Setup can close a running installed copy, ending its in-memory recording. The upgrade keeps your preferences and launch-at-sign-in choice. Open ProcGlass again after setup. Uninstalling removes the shortcuts and installed files while keeping your settings.

Click a ProcGlass graph in the Windows notification area to open or hide the timeline. If Windows places the icons in its notification overflow, open the overflow from the taskbar. Use the tray context menu or Ctrl+Q from the timeline to quit. Closing the timeline normally sends the app back to the tray, where it continues recording.

You can also open `procglass.exe` again to bring back the running timeline with its recorded history. Live monitoring and `--tray-replay` each have their own instance per Windows login session.

Use the pencil in the title bar to choose graphs and the pushpin beside each chart to toggle its notification icon. The gear opens Settings for close and startup behavior. Preferences are stored in `%LOCALAPPDATA%\ProcGlass\settings.ini`.

The Windows port records machine CPU, physical RAM, physical disk transfers and network interface traffic. Hardware sampling starts at 100 ms. Process sampling starts at 500 ms by default. For short bursts, open **Settings** and turn on **100 ms process sampling**. The change takes effect while recording and is saved for the next launch. It applies to CPU, working sets, supported process disk and network charges, and dedicated GPU memory. The hardware slider and one-second GPU engine queries stay independent.

The 500 ms default saves memory while ProcGlass runs in the tray. On Windows 11 Pro x64 build 26200, [two idle trials](performance/windows.md#windows-monitoring-costs-at-both-process-cadences) before opening the window averaged 44 MiB of private memory at 500 ms and 77 MiB at 100 ms. Average CPU time rose from 32 to 56 ms per second, with considerable variation between runs. Switching back to 500 ms keeps the existing five minutes and the larger buffers until the next launch. To use fast capture for one session, start ProcGlass with `procglass.exe --workloads-100ms`. Even at 100 ms a worker can start and finish between scans. Device discovery runs at startup. Restart ProcGlass to discover newly attached devices.

Two [five-minute controlled recordings](performance/windows.md#scheduled-bursts-over-five-minutes) at 100 ms separated the two workers in 2,995 and [2,998](performance/windows.md#client-storage-under-mixed-load) of 3,000 CPU intervals. The remaining intervals were ties. A 500 ms process interval grouped five bursts together. A large background job can still lead in CPU or RAM. Working sets rank by size, so the process that allocated memory most recently may be lower in the list.

On the CPU or RAM chart, hover to follow a job to its busiest worker. Select an interval and open **Contributors** to inspect individual members, even after they exit. CPU totals use observed core-seconds. RAM shows the mean sum of working sets during observed time. Gaps do not count as zero. Shared pages can count in several working sets, so their sum can exceed physical RAM in use. **Observed workloads** reports missed processes and missing readings.

Jobs are inferred from the process tree. Programs started by common shells, desktop launchers and service hosts start separate jobs. Sibling builds stay separate and nested build tools and compiler workers stay together. ProcGlass keeps observed ancestry after a parent exits, including for detached children. A worker first seen without an identifiable, strictly older parent starts its own job. Command lines are unavailable.

ProcGlass reads process names, CPU time and total working sets together. Full executable paths can appear later, after a background lookup checks the process lifetime. A protected process may have a name and counters even when Windows denies access to its path. If the system snapshot is unavailable, ProcGlass falls back to querying individual processes and may miss protected ones.

The first scan establishes a baseline. Later scans can include CPU used since a worker started if its creation time falls between scans. ProcGlass also tries to read final CPU time for up to 64 newly discovered workers during their first two seconds of tracking. Access restrictions, timing uncertainty and a full handle pool can leave part of a worker's CPU time unobserved. These final readings provide no memory or GPU measurements.

**Disk attribution** · On Windows 11 x64 build 26200, hover over a disk spike to see the busiest jobs and workers by read plus write charges **across all disks**. Pin a point for the combined rate or select a range for observed bytes. Open a job to inspect read and write rates separately. The physical disk graph still measures that disk alone. A cached write can be charged before the disk receives it, even if a different process flushes the file later. [Measured examples](performance/windows.md#windows-process-disk-charges)

The recorder needs consecutive readings of the same process. A worker that exits between readings can leave the interval partially covered. Other builds, unrecognized counter layouts and the fallback reader leave disk charges unavailable. Generic process I/O includes other kinds of traffic and is excluded.

**Network attribution** · On Windows 11 24H2 and later, ProcGlass checks whether Windows can read process network counters. Hover over the interface chart to see the observation window, the measured and missing process counts, and the busiest worker's received and sent rates. The process list covers **all interfaces including loopback**. A local transfer can appear as both sent and received in the same job. The graph shows only the selected interface's octets. [Loopback measurements on build 26200](performance/windows.md#windows-network-loopback-trials)

For both disk and network, choose **Contributors** and select a job to see its busiest worker over the pinned point or selected range. A point shows rates. A range shows bytes during covered time. Tray tooltips label the scope and time of recent process charges separately from the graph value. **Partial** means some lifetimes could not be measured. A missing list does not imply idle hardware. Network accounting for remote traffic and retransmissions has yet to be verified.

**NVIDIA profiling** · The Windows build does not expose precise execution or DRAM bandwidth. [Tests on driver 616.64](performance/windows.md#nvidia-device-and-process-sampling-limits) found a new device busy reading about every 200 ms. Polling every 100 ms cannot resolve shorter bursts. The process lists also missed alternating workers.

The busy chart uses [driver timestamps](performance/windows.md#timestamped-device-busy-windows) when available. It leaves the first six seconds blank while those timestamps settle. A slower hardware poll can return several complete windows. The latest value expires after one further window. Two independent readers agreed on the percentages but differed by up to 11.2 ms in window length. If the driver lacks buffered readings, ProcGlass polls the busy gauge at most once per second.

**GPU and VRAM** · On supported NVIDIA adapters, the charts use [NVML device totals](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlDeviceQueries.html). Hover the chart or tray icon, or pin a point on the chart, to see separate Windows rankings and observation times. VRAM ranks dedicated bytes at each process scan, every 500 ms or 100 ms. A reading becomes available after the next process scan confirms the worker's lifetime. It expires at twice the selected period. Selecting a range shows the last observation inside it. Shared system memory is excluded.

GPU ranks each process by its busiest engine on that adapter over about one second. Hover or pin a point to see the observation window that covers it. A selection shows the last window that overlaps it. The tray keeps the latest result for up to two seconds after that window ends. [Tests on an RTX 3080 Ti](performance/windows.md#gpu-counter-timing-trials) found that Windows sometimes credited short bursts to a later interval even when polled every 100 ms. Use these rankings for sustained activity. Different engines can run simultaneously and allocations can be shared, so the entries do not add up to the device total.

Attribution requires Windows Display Driver Model (WDDM) counters and a unique match to a single physical adapter. Missing counters, protected processes and ambiguous lifetimes can leave one or both lists incomplete. Restart after a driver or device change. [Tested hardware and limitations](performance/windows.md#wddm-process-counters)

**Resource pressure** · Pin a sample or open **Interval** on a range. CPU reports ready threads across the machine at most twice a second. RAM shows whether Windows signaled low physical memory. Disk counts outstanding requests on the selected physical disk, including those already in service. Compare with a preceding interval to see whether the queues grew. A busy device can still have short queues. A missing counter leaves the value unavailable, and a sampled zero can miss a burst between readings.

**Temperature** · The GPU chart shows the selected NVIDIA adapter's NVML temperature and the peak over a selected range. Readings are whole degrees Celsius, at most once per second and slower when hardware sampling is slower. Missing sensors and failed reads leave gaps. CPU and disk temperatures are unavailable. [Sensor and polling checks](performance/windows.md#windows-diagnostics)

Use `--no-workloads` to capture hardware alone. Quit the current live session before changing capture mode. Launch with `--show-window` to open the timeline immediately. Use `--tray-replay` for deterministic hardware and process activity.

License notices are in the `licenses` directory.
