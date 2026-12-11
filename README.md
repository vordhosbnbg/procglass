# ProcGlass

ProcGlass is a lightweight process and system monitor for Linux. Its desktop design pairs quiet history graphs in the system tray with a hardware timeline you can open, scrub, and inspect. Arch Linux with KDE Plasma is the first desktop target.

Select a stretch of CPU, memory, disk, network or GPU activity to see how much work happened and what changed. With workload capture enabled, CPU, disk and observed process memory also have ranked contributors. Open a job to follow its workers on the same time axis, including after they exit. Process ancestry and service metadata supply the names, so an unfamiliar tool appears under its recorded invocation.

## What runs today

The executable is `procglass`. Run it with no arguments to record hardware and workload history. ProcGlass keeps five minutes of hardware history. Each tracked chart displays its latest 30 seconds in the panel by default. Click any ProcGlass tray icon to show or hide the overview. It displays synchronized CPU, RAM, Disk and Network graphs. GPU and VRAM appear between RAM and Disk when a PCI graphics adapter is detected. The orange band shows the fraction of time any task stalled on CPU, memory or I/O, on a separate 0–100% scale. Hover to inspect, click to pin, or drag to select an interval. Scroll over the timeline to look back, and use **Follow live** to return to the newest sample. By default, ProcGlass starts in the tray and closing the window returns it there. Settings has independent **Start minimized in tray** and **Minimize to tray on close** checkboxes. With the close option off, closing exits. Quit always exits. If no tray host is available, ProcGlass opens a window and closing it exits. [Development roadmap](docs/ROADMAP.md)

Hover a tray graph for its latest reading and up to three recorded contributors. **Hover contributors** controls the line count in both the tray and the overview. CPU contributor percentages use whole-machine capacity.

Use **Tray on** or **Tray off** in a chart header to show or hide its tray graph. ProcGlass saves the choice for each chart and its device binding. GPU and VRAM icons that follow the overview’s adapter selector show the selected adapter. A plain ProcGlass icon remains available for Open and Quit when all tray graphs are off.

Each tray graph advances in whole-pixel steps, retaining the peak reading in each completed time column. CPU and GPU show utilization. RAM and VRAM show the fraction of capacity used. Disk and Network combine both directions on a fixed logarithmic throughput scale. Missing measurements leave gaps. The tray uses the overview’s graph background and resource colors in both themes. ProcGlass supplies one 64 × 64 pixel bitmap per tray graph by default. For another tray slot size, set `PROCGLASS_TRAY_PIXELS` to its physical width in pixels (16–128) before launching.

Minimizing the window or closing it to the tray stops chart rendering while collection continues. On KWin 6.8.4, a window fully covered by another window can still render because KWin reports it as visible.

Wide windows show the resource and its headline reading on the left, a shared time axis in the center, and individual series and units on the right. The disk and network headlines show the combined rate in both directions. In narrow windows the legend moves above each graph.

In Settings, **Stack CPU by core** shows how each logical CPU contributed to machine utilization. Hover a band to read its CPU number and utilization at the measured time. Each zoomed-out column uses one simultaneous peak measurement. The amber strip still shows system pressure. In replay, compare eight seconds (one saturated core) with twenty seconds (four cores at 25%).

The RAM row shows used RAM (total minus the kernel’s estimate of available RAM) and anonymous resident pages. Interval details also report available RAM. Disk and network rows each name one device. The default is the first physical whole disk and physical interface in lexical order. Set `PROCGLASS_DISK` and `PROCGLASS_INTERFACE` before launch to inspect a particular partition, virtual device, or interface. Missing observations leave a gap. The `--tray-replay` fixture includes a 64 MiB/s read burst with little waiting and a slower read with 75% system I/O stall time.

The **GPU** graph shows device-wide busy time on a 0–100% scale. On multi-GPU systems, use **GPU adapter** below the graph to switch the full five-minute history, including a pinned interval or comparison. Capture discovers up to 16 PCI graphics adapters at startup and identifies each by model or vendor and PCI address. The NVIDIA backend reads NVML from the installed driver. The sysfs backend reads `gpu_busy_percent` where available, including supported AMD GPUs. The hardware slider sets the polling interval. The driver may update its utilization reading more slowly. A suspended device or an unavailable counter leaves a gap. [NVIDIA utilization](https://docs.nvidia.com/deploy/nvml-api/latest/api/structnvmlUtilization__t.html) · [AMDGPU utilization](https://docs.kernel.org/gpu/amdgpu/thermal.html)

The **VRAM** graph uses the same adapter selector. Hover or pin to read used video memory and capacity at that time. A selected interval shows the recorded peak. NVIDIA uses the framebuffer bytes returned by NVML v2, whose used figure includes the driver’s reservation. AMD uses the VRAM pool reported by the kernel, including a fixed carve-out on integrated graphics when the driver exposes one. Shared system-memory allocations are excluded. Capacity and usage can be unavailable independently. [NVIDIA memory accounting](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlDeviceQueries.html) · [AMDGPU memory counters](https://docs.kernel.org/gpu/amdgpu/driver-misc.html)


CPU, GPU and Disk have a thin translucent temperature line on a fixed 0–120 °C scale. While following live, the line reaches the right edge at the latest valid reading and steps when the temperature changes. The interval inspector reports the highest recorded temperature in the selected range. CPU and GPU temperature follow the hardware interval, which defaults to 100 ms. Intel uses the `x86_pkg_temp` thermal zones when available and falls back to `coretemp`. AMD CPU temperature uses `k10temp`. NVIDIA uses NVML’s fractional-degree field when supported, with its whole-degree API as a fallback. AMD GPU temperature uses hwmon. Disk temperature uses the selected drive’s NVMe composite or ATA `drivetemp` reading at most once a second. ATA drives are queried after observed I/O to limit interference with standby. Missing readings leave gaps. [Linux hwmon](https://docs.kernel.org/hwmon/sysfs-interface.html) · [ATA drive temperature](https://docs.kernel.org/hwmon/drivetemp.html)

Drag across a plot to inspect its interval. The inspector integrates transfer rates to bytes, shows machine CPU percentage and work in core-seconds excluding stolen CPU time, and reports memory at the start, peak, end and net change. Click another row heading or use the resource selector to keep the same time range. **Compare previous interval** uses the immediately preceding range of equal length. Partially covered values include their observed duration. A pinned instant shows the bounds of its original sample.

**Settings → Hover contributors** shows up to three recorded contributors under the pointer and identifies the observation time or interval. CPU values are in cores, RAM is observed task RSS, and disk rows rank units by read plus write throughput on that disk. Network records interface totals. On supported NVIDIA drivers, GPU shows a timestamped per-process SM sample and VRAM shows a separate client memory snapshot. Choose zero to hide the ranking.

**Settings → Peak labels** marks up to three activity peaks per chart. **Temperature peak labels** independently marks up to three temperature peaks. Both default to one. Each label shows the series and recorded value. A flat summit gets one marker at its first sample. Activity peaks on different scales rank by the fraction of each series’ axis.

Choose **Edit graphs** to change the overview. **+** lists the available devices. Drag a row by its handle to reorder it, or use **−** to remove it. **Done editing** returns to the timeline. ProcGlass saves the order and tracks the selected devices while the window is closed. A GPU or VRAM row bound to **GPU adapter selector** keeps the available adapters ready to switch. A row bound to a named adapter tracks that device.

Press **F6** to focus the hardware timeline. **Space** pins the latest visible instant or clears a selection. **Left/Right** move the pin by one second, **Shift+Left/Right** extend a selection, and **Up/Down** change resource. **Z** switches between 30 seconds and five minutes, **Page Up/Down** pan, and **End** resumes following live data. **Tab** moves through the inspectors. **Enter** opens a contributor or its member selector, and **Backspace** returns from its tracks to the selected contributor.

Hold **Ctrl** and scroll up over a hardware or workload chart to zoom in at the pointer. Scroll down with Ctrl to zoom out. Wheel and touchpad gestures share a continuous range from one second to five minutes. **Follow live** keeps the chosen span. With **Animate transitions** enabled, the chart reveals each newly measured interval as it scrolls into view. At the default cadence the live edge trails capture by about 0.1 seconds. Scroll over a hardware or workload plot to pan through history, or grab it with the middle mouse button. Drag right to see older readings and left to return toward live.

The window uses bundled Inter for controls and labels and Hack for measurements, timestamps and commands. It follows the desktop color scheme. Open the **Settings** gear at the top right and use **Theme** for a light or dark override during the current session, or **Ctrl+T** to switch while keeping keyboard focus. In Settings, **UI scale** sizes the layout and its text, and **Font scale** further adjusts both font families. Each slider uses the desktop-derived size as 100%. **Animate transitions** eases chart navigation, Settings, appearance changes and inspector views. Turn it off for immediate changes. Hardware and workload charts share each resource’s color in both themes. CPU is yellow, RAM is blue, GPU is green, VRAM is teal, Disk is purple, and Network is slate. Unmeasured time stays blank. The ProcGlass title bar has a static lens icon and native window actions. Drag it to move, double-click to maximize or restore, or use **F10**, **Tab** and **Enter** for the three window controls. Closing returns to the tray when available.

In **Settings → Hardware sampling interval**, choose 0.1–1.0 seconds in tenths or 1–10 seconds in whole seconds. The default is 0.1 seconds. Changes apply immediately to hardware charts and the tray for the current session. By default, ProcGlass requests process CPU, cgroup membership and, on supported kernels, RSS from the [BPF helper](docs/BPF-COLLECTOR.md) every 100 ms. RSS supplies RAM contributors in the overview and tray. Service counters are read every 500 ms. Without a working helper, process and service scans run every four seconds. Use `--workloads` to force four-second sampling or `--no-workloads` for hardware history only. On supported NVIDIA devices they fetch buffered per-process GPU utilization every second and snapshot per-process VRAM every two seconds. Utilization keeps the driver’s observation times. Aggregate GPU and VRAM use the hardware sampling interval.

Open **Settings → Workload capture** to see the active source, process sampling interval, and any collector failure. [Collector setup and fallback](docs/BPF-COLLECTOR.md#systemd-deployment)

## Install on Arch Linux

The Arch Linux x86-64 `procglass` package includes the desktop and its BPF workload collector. Opening ProcGlass from an active local login starts the helper through systemd and enables 100 ms workload capture on supported kernels. [Arch package downloads and verification](docs/PACKAGING.md#install-on-arch-linux-x86-64)

## Build on Linux

Use CMake 3.28 or newer, Ninja, Clang with a C++23 standard library supporting `std::expected`, Vulkan headers and loader, the offline GLSL compiler `glslc`, `rsvg-convert` for the application icon, Zstandard for bundled fonts, and development packages for the SDL desktop backends. On Arch, the relevant packages include `base-devel`, `clang`, `cmake`, `ninja`, `vulkan-headers`, `vulkan-icd-loader`, `shaderc`, `pkgconf`, `librsvg`, `zstd`, `glib2`, `dbus`, `wayland`, `wayland-protocols`, `libglvnd`, `libxkbcommon`, and `libx11`. SDL reports which desktop backends it detected at configure time. The unit tests and headless commands run without a display. The desktop window requires a working Vulkan driver.

Clone the repository with its pinned desktop dependencies, then configure, build, and test.

```sh
git clone --recurse-submodules https://github.com/vordhosbnbg/procglass.git
cd procglass
cmake --preset linux-clang-debug
cmake --build --preset linux-clang-debug
ctest --preset linux-clang-debug
```

In an existing checkout, run `git submodule update --init --recursive` after pulling changes to dependency pins. The same command initializes a plain clone. Configure and build then operate offline. Use the `linux-clang-release` preset for performance measurements. Each preset has its own directory under `build/`. [Dependency pins and licenses](docs/DEPENDENCIES.md)

To install the executable, launcher entry, scalable icon and license notices for your user, run `cmake --install build/linux-clang-release --prefix "$HOME/.local"` after a Release build. The launcher expects the installation’s `bin` directory on your desktop session’s `PATH`.

The [packaging preset](docs/PACKAGING.md) stages stripped desktop and collector binaries in separate install roots.

## Run

```sh
./build/linux-clang-debug/procglass
./build/linux-clang-debug/procglass --tray-replay
./build/linux-clang-debug/procglass --version
./build/linux-clang-debug/procglass --replay
./build/linux-clang-debug/procglass --sample
```

Replay reports **50.0% mean CPU over 3000 of 4000 ms**. The uncovered second is an intentional gap. A selected range is weighted by the duration of its observed intervals. For a selection that cuts an interval, the overlapping portion uses that interval’s measured average.

The live check takes two readings of the aggregate `cpu` row in `/proc/stat`, about one second apart. Its percentage is normalized across the machine. Idle and I/O-wait ticks count as idle for this measure, and guest ticks are already included in the user and nice counters. Run `procglass --help` for the available commands.

ProcGlass retains five minutes of process and cgroup observations alongside the hardware timeline. Capture starts in the tray and continues while the window is closed. Select a time or drag an interval to rank contributors for the selected hardware row. Open a contributor to see its resource tracks. The member selector expands repeated siblings into individual PID lifetimes. Click a track to pin the time across the window. Open **Observed workloads** to filter a captured scan by executable, PID or unit. Select a row to inspect the recorded command, job ancestry, unit and available CPU, storage and residency measurements. Workers that start and exit between scans can contribute to a unit total without leaving an observed process identity. [Capture cost and coverage](docs/performance/attribution.md) · [Optional Linux BPF collector](docs/BPF-COLLECTOR.md)

Hovering CPU, RAM or Disk contributors shades the scan interval on that chart. Procfs CPU, RAM and Disk highlights stop at the recorded scan boundary. Missing RAM or selected-disk contributor data leaves gaps unshaded. The latest BPF CPU, GPU or VRAM contributor reading can extend to the visible edge until another observation or a recorded gap arrives.

For frame diagnostics, launch the desktop with `PROCGLASS_TRACE_FRAMES=1`. Standard error records sample arrivals and successful window submissions with monotonic timestamps, the visible state, and the selected capture range. Each `procglass work` record describes a paint attempt, including work spent on a retry or a second layout pass. Summarize a trace with `python3 tools/summarizeFrameWork.py frames.log`. The table groups attempts by wake cause and reports median chart scans, tessellated series, chart vertices, layout passes and whole-window geometry upload bytes. Its final three columns total ImGui allocations, Vulkan submissions and accepted presentation requests. On Wayland, the summary also reports compositor-confirmed presentations, discards and median frame spacing when available. Leave tracing disabled for CPU timing runs. [Chart rendering baseline](docs/performance/chart-rendering.md)

On supported Wayland Vulkan drivers, `damage_rects` in the frame trace counts the rectangles sent on a partial presentation. Set `PROCGLASS_FULL_WINDOW_DAMAGE=1` for a full-window reference run.

## Source layout

| Location | Responsibility |
| --- | --- |
| `src/core/` | Timestamped intervals, bounded history, range summaries. Has no OS, windowing, or graphics dependency. |
| `src/collect/linux/` | Linux counter acquisition and interpretation. The reader accepts a stream so tests can supply fixed kernel data. |
| `src/app/` | The executable, desktop lifecycle, Plasma tray, and timeline renderer. |
| `tests/` | Headless tests of the production libraries. CTest also exercises the replay through the executable. |
| `cmake/` | Desktop dependency targets and build options. |
| `external/` | Pinned Git submodules for SDL3, Dear ImGui, volk, Inter and Hack. |

To work on the history or Linux collector without fetching desktop sources, use a separate build directory.

```sh
cmake -S . -B build/headless -G Ninja -DPROCGLASS_BUILD_APP=OFF
cmake --build build/headless
ctest --test-dir build/headless --output-on-failure
```

[Work items and acceptance checks](docs/ROADMAP.md) · [Contributor guidance](AGENTS.md) · [MIT license](LICENSE)
