# ProcGlass

ProcGlass is a lightweight process and system monitor for Linux. Its desktop design pairs a quiet history graph in the system tray with a hardware timeline you can open, scrub, and inspect. Arch Linux with KDE Plasma is the first desktop target.

The main window will let you select a stretch of CPU, memory, disk, or network activity and see how the work was distributed. Opening a workload shows its CPU, storage and available memory history on the same axis. Process ancestry and system service descriptions supply the names, so an unfamiliar tool can appear under its actual invocation. More detailed recording is planned for short events such as compiler workers exiting between samples or a game submitting a frame.

## What runs today

The executable is `procglass`. Run it with no arguments to start the CPU tray graph and record CPU, memory, disk and network history. It retains up to 300 observations over the last five minutes and displays the latest 30 seconds in the panel. Activate the tray icon to open four synchronized hardware rows. The orange band shows the fraction of time any task stalled on CPU, memory or I/O, on a separate 0–100% scale. Hover to inspect, click to pin, or drag to select an interval. Scroll over the timeline to look back, select the five-minute view for the full recording, and use **Follow live** to return to the newest sample. Close returns to the tray and Quit exits. [Development roadmap](docs/ROADMAP.md)

The memory row shows the kernel’s estimate of available RAM and its anonymous resident pages. Disk and network rows each name one device. The default is the first physical whole disk and physical interface in lexical order. Set `PROCGLASS_DISK` and `PROCGLASS_INTERFACE` before launch to inspect a particular partition, virtual device, or interface. Missing observations leave a gap. The `--tray-replay` fixture includes a 64 MiB/s read burst with little waiting and a slower read with 75% system I/O stall time.

Drag across a plot to inspect its interval. The inspector integrates transfer rates to bytes, shows machine CPU percentage and work in core-seconds excluding stolen CPU time, and reports memory at the start, peak, end and net change. Click another row heading or use the resource selector to keep the same time range. **Compare previous interval** uses the immediately preceding range of equal length. Partially covered values include their observed duration. A pinned instant shows the bounds of its original sample.

## Build on Linux

Use CMake 3.28 or newer, Ninja, Clang with a C++23 standard library supporting `std::expected`, Vulkan headers and loader, and development packages for the SDL desktop backends. On Arch, the relevant packages include `base-devel`, `clang`, `cmake`, `ninja`, `vulkan-headers`, `vulkan-icd-loader`, `pkgconf`, `glib2`, `dbus`, `wayland`, `wayland-protocols`, `libxkbcommon`, and `libx11`. SDL reports which desktop backends it detected at configure time. The unit tests and headless commands run without a display. The desktop window requires a working Vulkan driver.

Clone the repository with its pinned desktop dependencies, then configure, build, and test.

```sh
git clone --recurse-submodules https://github.com/vordhosbnbg/procglass.git
cd procglass
cmake --preset linux-clang-debug
cmake --build --preset linux-clang-debug
ctest --preset linux-clang-debug
```

In an existing checkout, run `git submodule update --init --recursive` after pulling changes to dependency pins. The same command initializes a plain clone. Configure and build then operate offline. Use the `linux-clang-release` preset for performance measurements. Each preset has its own directory under `build/`. [Dependency pins and licenses](docs/DEPENDENCIES.md)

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

Run `procglass --workloads` to retain five minutes of process and cgroup observations alongside the hardware timeline. Capture starts in the tray and takes a scan every four seconds, including while the window is closed. Select a time or drag an interval to rank contributors for the selected hardware row. Open a contributor to see its resource tracks. The member selector expands repeated siblings into individual PID lifetimes. Click a track to pin the time across the window. Open **Observed workloads** to filter a captured scan by executable, PID or unit. Select a row to inspect the recorded command, job ancestry, unit and available CPU, storage and residency measurements. Workers that start and exit between scans can contribute to a unit total without leaving an observed process identity. [Capture cost and coverage](docs/performance/attribution.md)

For frame diagnostics, launch the desktop with `PROCGLASS_TRACE_FRAMES=1`. Standard error records sample arrivals and successful window submissions with monotonic timestamps, the visible state, and the selected capture range. Leave tracing disabled for timing runs.

## Source layout

| Location | Responsibility |
| --- | --- |
| `src/core/` | Timestamped intervals, bounded history, range summaries. Has no OS, windowing, or graphics dependency. |
| `src/collect/linux/` | Linux counter acquisition and interpretation. The reader accepts a stream so tests can supply fixed kernel data. |
| `src/app/` | The executable, desktop lifecycle, Plasma tray, and timeline renderer. |
| `tests/` | Headless tests of the production libraries. CTest also exercises the replay through the executable. |
| `cmake/` | Desktop dependency targets and build options. |
| `external/` | Pinned Git submodules for SDL3, Dear ImGui, and volk. |

To work on the history or Linux collector without fetching desktop sources, use a separate build directory.

```sh
cmake -S . -B build/headless -G Ninja -DPROCGLASS_BUILD_APP=OFF
cmake --build build/headless
ctest --test-dir build/headless --output-on-failure
```

[Work items and acceptance checks](docs/ROADMAP.md) · [Contributor guidance](AGENTS.md) · [MIT license](LICENSE)
