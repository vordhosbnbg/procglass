# Build and develop ProcGlass

## Requirements

For Windows 11 x64, see [native builds and checks](#headless-builds-and-checks) and [building the MSI and portable ZIP](PACKAGING.md#build-the-windows-x64-packages).

The Linux desktop build uses CMake 3.28 or newer, Ninja, Clang with a C++23 standard library that supports `std::expected`, Vulkan headers and loader, `glslc`, `rsvg-convert`, Zstandard, and development packages for GLib/GIO and the SDL desktop backends. The desktop window requires a working Vulkan driver. CMake reports the SDL backends it enables.

On Arch Linux, install the following build dependencies for Wayland and X11.

```sh
sudo pacman -S --needed base-devel clang cmake ninja pkgconf \
  vulkan-headers vulkan-icd-loader shaderc librsvg zstd glib2 dbus libglvnd \
  wayland wayland-protocols libxkbcommon libdecor \
  libx11 libxext libxcursor libxfixes libxi libxrandr libxss libxtst
```

The BPF helper has separate build and kernel requirements. [Build the collector](BPF-COLLECTOR.md)

## Build and test

Use the recursive clone in the [README](../README.md#try-it) for a new checkout. Run `git submodule update --init --recursive` after a plain clone or after pulling changes to dependency pins. Configure and build work offline once the pinned sources and system libraries are present. [Dependency pins and licenses](DEPENDENCIES.md)

```sh
cmake --preset linux-clang-debug
cmake --build --preset linux-clang-debug
ctest --preset linux-clang-debug
```

Use `linux-clang-release` for performance measurements. Each preset has a separate directory under `build/`. Reserve `linux-clang-package` for packaging validation and release builds. [Packaging](PACKAGING.md)

After a Release build, run `cmake --install build/linux-clang-release --prefix "$HOME/.local"` to install the desktop executable, launcher, icon, and license notices for your user. The launcher expects the installation’s `bin` directory on the desktop session’s `PATH`.

## Headless builds and checks

Use a separate build directory to work on the history or Linux collection libraries without fetching the desktop dependencies.

```sh
cmake -S . -B build/headless -G Ninja -DPROCGLASS_BUILD_APP=OFF
cmake --build build/headless
ctest --test-dir build/headless --output-on-failure
```

Native Windows headless checks use CMake, Ninja and LLVM-MinGW with a C++23 standard library. The initial port has been checked with LLVM-MinGW's Clang 23.1.4. No desktop submodules, Vulkan driver or Linux compatibility layer are needed for these checks.

```powershell
cmake --preset windows-clang-headless-debug
cmake --build --preset windows-clang-headless-debug
ctest --preset windows-clang-headless-debug
```

Use `windows-clang-headless-release` for the equivalent optimized checks. These presets build portable libraries, native Windows collectors and headless fixtures.

From an x64 Visual Studio Developer PowerShell with MSVC, Ninja and CMake on `PATH`, run the same fixtures through `cmake --preset windows-msvc-headless`, `cmake --build --preset windows-msvc-headless-debug` and `ctest --preset windows-msvc-headless-debug`. Substitute `release` in the build and test commands for the optimized configuration. CI discovers the installed C++ desktop toolchain with `vswhere` and initializes its developer shell before building; the preset is independent of the Visual Studio IDE version. Native desktop checks remain separate.

On a host with an active network interface, run `procglass_windows_recorder_test.exe --require-interface` from the build output directory. This checks receive and transmit readings before and after a hardware cadence change at both process cadences. CI also runs `--require-legacy-network` on Windows Server 2022. This stricter check requires a build below 26100 with interface readings and no process network history. Run `procglass_windows_network_probe.exe --self-test` alongside it to check the native capability and handle counts.

For the display-free SDL/ImGui UI fixtures on Windows, initialize the pinned submodules and install the Vulkan SDK, then use `windows-clang-ui-debug` or `windows-clang-ui-release` for configure, build and CTest. These presets enable `PROCGLASS_BUILD_UI` while leaving the desktop executable off. Font compression builds from the pinned Zstandard source; the native icon build tool uses Windows software rendering. They require neither pkg-config, GLib nor a Unix SVG tool. The ordinary headless presets still skip the UI dependencies.

The Windows 11 x64 desktop build also needs `glslc` from the Vulkan SDK on `PATH`. The [Ampere reference generator](performance/nvidia-profile-portability.md#native-reference-generation) uses the C++ toolchain. Python 3.10 or later with `zlib` enables extra offline comparisons. Without it, the desktop and native counter tests still build. A non-package development build can omit the backend with `-DPROCGLASS_WINDOWS_AMPERE=OFF`. Use a native LLVM-MinGW shell with CMake and Ninja. Initialize the submodules before configuring.

```powershell
cmake --preset windows-clang-release
cmake --build --preset windows-clang-release
ctest --preset windows-clang-release
./build/windows-clang-release/procglass.exe --show-window --tray-replay
```

`windows-clang-release` links the LLVM-MinGW C++ runtime and unwinder statically for the app, tests and build tools. You can run `procglass.exe` without `libc++.dll` or `libunwind.dll` on `PATH`. Windows supplies the system DLLs, including the Universal CRT. Opening the timeline still requires a Vulkan driver.

Use `windows-clang-debug` for the equivalent debug build. Launch without arguments to capture CPU, physical RAM, disk, network and Windows process CPU and working sets. ProcGlass saves desktop preferences to `%LOCALAPPDATA%\ProcGlass\settings.ini`. Native qualification is listed in R-071 and R-072 of the [roadmap](ROADMAP.md).

On an interactive Windows desktop, run `./build/windows-clang-release/procglass_windows_tray_test.exe --shell` to check icon restoration. This test registers and removes its own icon, delivers the taskbar recreation message to its own window, then verifies that Explorer accepts updates to the restored icon. The routine CTest fixture simulates notification area responses so it can also run without Explorer.

The desktop executable also provides display-free commands.

| Command | Result |
| --- | --- |
| `procglass --help` | Available launch modes and options. |
| `procglass --version` | ProcGlass, SDL, and Dear ImGui versions. |
| `procglass --replay` | Deterministic check reporting 50.0% mean CPU over 3000 of 4000 ms. One second has no reading. |
| `procglass --sample` | Live one-second CPU check. Linux uses aggregate `/proc/stat` readings. Windows uses the native machine CPU counters. |

## Frame diagnostics

Run with `PROCGLASS_TRACE_FRAMES=1` and save stderr. Trace records include sample arrivals, visible state, capture range, window submissions and paint attempts, including retries. Run `python3 tools/summarizeFrameWork.py frames.log` to group work by wake cause and inspect chart preparation, layout, uploads, ImGui allocations, submissions, and presentations. On Wayland, the summary also shows confirmed presentations, discards, and frame spacing when available. `damage_rects` counts the rectangles sent on a partial presentation. Set `PROCGLASS_FULL_WINDOW_DAMAGE=1` for a full-window reference run. Leave tracing off for CPU timing runs. [Rendering measurement method](performance/chart-rendering.md#workload)

## Source layout

| Location | Responsibility |
| --- | --- |
| `src/core/` | Portable intervals, bounded history, and range summaries. |
| `src/collect/` | Portable counter values, interval conversion, owned capture snapshots and replay. |
| `src/collect/linux/` | Linux device and workload counters and their interpretation. |
| `src/collect/windows/` | Windows clocks, native counters, discovery and the resident recorder. |
| `src/app/` | Desktop lifecycle, Plasma and Windows tray transports, and timeline renderer. |
| `tests/` | Production library checks and headless executable replay. |
| `cmake/` | Dependency targets and build options. |
| `external/` | Pinned dependency submodules. |

[Contributor guidance](../AGENTS.md) · [Development roadmap](ROADMAP.md)

## Linux NVIDIA performance counters

Linux x86-64 builds include the [Ampere generator](architecture/0008-ampere-counters.md) by default. Configuration checks the repository seed. Building needs no CUDA SDK, NVIDIA kernel sources, private board profile or network access. The old `PROCGLASS_NVIDIA_PROFILE` and `PROCGLASS_NVIDIA_SOURCE` inputs are unused. Configure with `-DPROCGLASS_LINUX_AMPERE=OFF` for NVML alone.

The normal CTests use synthetic hardware and the anonymous Windows reference. To check a physical device, use its full PCI address from the GPU selector. The following example assumes a Release build and an available profiler. Run it as the desktop user with existing counter permission.

```sh
ctest --preset linux-clang-release -R '^linux[.]nvidia-' --output-on-failure
build/linux-clang-release/procglass_nvidia_test --live 0000:03:00.0
```

The live check acquires the selected device twice and verifies contention, ring wrap, 100 ms continuity and allocation-free draining. Replace `--live` with `--sustained` for five minutes of intervals before the reopen. Both checks reserve the profiler temporarily. [Supported devices and fallback](USER-GUIDE.md#nvidia-performance-counters)
