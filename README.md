# ProcGlass

[![Linux and Windows CI](https://github.com/vordhosbnbg/procglass/actions/workflows/ci.yml/badge.svg?branch=main&event=push)](https://github.com/vordhosbnbg/procglass/actions/workflows/ci.yml?query=branch%3Amain+event%3Apush)

ProcGlass is a process and system monitor for Linux and Windows 11 x64. See the last 30 seconds in your system tray, then open the timeline to find out what was behind a spike.

[Build and try ProcGlass](#try-it)

![Live ProcGlass timeline showing CPU, RAM, GPU execution and DRAM bandwidth, VRAM, disk, and network activity](docs/design/procglass-overview.webp)

*A live 30-second capture on Arch Linux with KDE Plasma. The RTX 3080 Ti graph uses [optional NVIDIA performance counters](docs/USER-GUIDE.md#nvidia-performance-counters).*

## What you can do

- **Keep an eye on the system.** Choose which charts appear in the tray. Hover for the latest reading and available contributors, or click any graph to show or hide the timeline. Capture continues while the window is closed to the tray.
- **Look back across your hardware.** Zoom and pan through five minutes of synchronized CPU, RAM, GPU, VRAM, disk, and network history. Choose which devices to track and arrange their charts.
- **Investigate a spike.** Hover over a sample or drag across an interval to see what happened. When contributor data is available, open a process or job to follow its workers and resource use on the same timeline.

![Six live ProcGlass graphs in the KDE Plasma tray. The CPU tooltip shows a Clang build using 92.1% of the machine’s CPU capacity.](docs/design/procglass-plasma-tray.webp)

## Try it

**Windows 11 x64** · Download the `windows-release` artifact from a successful [CI build](https://github.com/vordhosbnbg/procglass/actions/workflows/ci.yml?query=branch%3Amain). Run the MSI to install under Program Files for all users, or extract the portable ZIP and run `procglass.exe`. The timeline requires a Vulkan driver. Both packages offer opt-in 100 ms GPU execution and DRAM bandwidth on compatible NVIDIA Ampere adapters. [Windows guide and supported counters](docs/WINDOWS.md) · [Build the MSI and ZIP](docs/PACKAGING.md#build-the-windows-x64-packages)

**Linux** · KDE Plasma on Arch Linux with a Vulkan driver is the primary tested setup. Install the build requirements before running the example. [Linux build requirements](docs/BUILDING.md#requirements)

```sh
git clone --recurse-submodules https://github.com/vordhosbnbg/procglass.git
cd procglass
cmake --preset linux-clang-release
cmake --build --preset linux-clang-release
./build/linux-clang-release/procglass --tray-replay
```

Open the timeline from the tray if ProcGlass starts there. Launch without `--tray-replay` to monitor your system. [Integrated Intel graphics on Linux](docs/USER-GUIDE.md#intel-integrated-graphics-on-linux) can report the GPU clock, sleep residency and client buffers, plus engine activity, graphics traffic and power with performance access. Linux x86-64 builds include [100 ms NVIDIA counters](docs/USER-GUIDE.md#nvidia-performance-counters) for compatible Ampere GPUs with profiling permission.

The Arch x86-64 package bundles the app and its socket-activated BPF helper. On supported kernels the helper provides 100 ms workload capture and can read integrated Intel performance counters for an unprivileged desktop. Without it, ProcGlass uses four-second procfs scans and locally accessible GPU readings. [Build the Arch package](docs/PACKAGING.md#build-the-arch-package-locally)

## Performance at 500 ms

The test compared a 500 ms ProcGlass benchmark build with KDE System Monitor’s History page at its stock 500 ms cadence on the same 4K Plasma desktop. ProcGlass ran with animations off and all six tray graphs enabled.

| Metric | ProcGlass | KDE History |
| --- | ---: | ---: |
| Monitor and collector CPU | 3.43% | 3.91% |
| CPU including KWin and Plasma | 8.37% | 7.35% |
| App VRAM | 41 MiB | 93–94 MiB |
| Timed app GPU actions | 2.59 ms/s | 41.07 ms/s |

CPU percentages are relative to one logical core. GPU timings cover actions within each app’s scheduled GPU context in one short trace per app. [Full benchmark and methodology](docs/performance/kde-system-monitor.md#cadence-controlled-follow-up)

## Documentation

- Learn the controls and see what each metric measures. [User guide](docs/USER-GUIDE.md)
- Build, test, install, or work on the headless libraries. [Developer setup](docs/BUILDING.md)
- See what’s shipped and what’s planned. [Roadmap](docs/ROADMAP.md)
- Explore the cost of live scrolling and sampling. [Rendering measurements](docs/performance/chart-rendering.md) · [Capture measurements](docs/performance/attribution.md)

[MIT license](LICENSE)
