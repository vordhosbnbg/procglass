# CPU monitoring cost on Plasma

Measured 2026-12-07 on Arch Linux, kernel 7.3.7-zen1-1-zen, Plasma/KWin 6.8.4, Intel Core i7-5820K (6 cores, 12 threads), NVIDIA RTX 3080 Ti with driver 620.85.02, and Clang 23.1.5. The desktop used the Release preset, native SDL Wayland and Vulkan in an isolated 1440 × 900 KWin session with a real Plasma tray host. These measurements cover the CPU monitor at revision `bae7e48` with the 0.2.1 measurement tools. The worker sampled once per second and retained 300 intervals or five minutes.

## Measurements

Each mode ran in a fresh process. Three rounds rotated the order of the six modes. Each paired an eight-second idle interval with a clean eight-job Release build of the headless libraries and their tests. Build trees and file caches were warm. Timing runs used the live source with frame tracing disabled. The scrub driver sent pointer motion across the plot at 30 Hz through the isolated compositor. Visible idle had a stationary pointer. The sampler probe ran the production worker with its main thread asleep until exit.

The table reports medians of the three runs. CPU is process CPU milliseconds per wall second across all threads. RSS is the end-of-idle resident set including shared mappings. Build-end RSS differed by at most 0.02 MiB from idle in each run. Switches are voluntary context switches per second summed across all threads. No measured thread exited during an observation.

| Mode | Idle CPU ms/s | RSS MiB | Idle switches/s | Build CPU ms/s | Build switches/s | Build wall seconds (range) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Absent | — | — | — | — | — | 2.63 (2.54–2.70) |
| Sampler only | 0.11 | 4.02 | 1.0 | 0.05 | 0.79 | 2.55 (2.54–2.61) |
| Tray before opening | 0.76 | 9.45 | 6.0 | 0.52 | 6.85 | 2.61 (2.56–2.63) |
| Tray after hiding | 0.85 | 163.25 | 10.5 | 0.44 | 9.13 | 2.53 (2.52–2.67) |
| Visible idle | 4.49 | 163.14 | 60.0 | 3.74 | 95.62 | 2.51 (2.51–2.57) |
| Active scrubbing | 24.09 | 162.87 | 361.1 | 20.78 | 377.12 | 2.53 (2.52–2.55) |

Hidden RSS ranged from 163.09 to 201.56 MiB. Build times overlap the absent baseline. These short runs establish a reference for larger regressions. They do not resolve small differences in build time. Exact scheduler wakeups were unavailable to the ordinary user. The kernel had scheduler statistics disabled, and the wakeup tracepoints were inaccessible. The switch counts include worker, driver and transport threads. CPU and memory figures exclude the compositor and panel.

In a **separate diagnostic pass**, five one-second NVIDIA samples spanned about four seconds. The sampler and cold tray had no process entry on the GPU. The hidden, visible-idle and scrubbing cases each retained 8 MiB of framebuffer memory per the driver. ProcGlass submitted zero frames before first open and while hidden, four frames with a stationary pointer, and 93 during scrubbing. The driver gave no numeric per-process SM utilization for idle or hidden. Scrubbing returned 0–6% SM on its numeric samples, with one unavailable sample.

## Repeating the measurements

Build both binaries with the same compiler, build type, and revision. The sampler probe waits on standard input and joins its worker when the input closes.

```sh
cmake --preset linux-clang-release
cmake --build --preset linux-clang-release --target procglass procglass_sampler_probe
cmake -S . -B build/cost-workload -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ -DPROCGLASS_BUILD_APP=OFF
cmake --build build/cost-workload --parallel 8
```

On a Plasma session, leave the app in the desired mode throughout both measurements. Use the PID of the sampler probe for the collector-only row and the PID of the desktop for the four tray/window rows. Omit the PID argument for the absent baseline. Clean only the dedicated workload tree between builds.

```sh
python3 tools/measureBaseline.py --pid "$monitorPid" --seconds 8
ninja -C build/cost-workload -t clean
python3 tools/measureBaseline.py --pid "$monitorPid" -- cmake --build build/cost-workload --parallel 8
```

For diagnostics, launch the same mode with `PROCGLASS_TRACE_FRAMES=1` and count the change in submitted frames during the observation. Run `nvidia-smi pmon -s um -c 5` separately from timing. Look up the monitor's PID in the rows. A dash means that the driver did not provide a numeric reading. Recheck with the desktop's actual backend, hardware, driver and sample cadence when changing collection or rendering.

## Background budgets

Keep the readiness-driven tray transport. R-002 compared its main-thread switches directly against a polling transport. Across all pre-window threads the steady live tray used six voluntary switches per second. On this host the initial cold-tray budgets are 2 CPU ms/s, 12 MiB RSS, eight voluntary switches/s, and zero frame submissions or GPU contexts. Evaluate these over repeated idle runs. The sampler-only reference is 0.25 CPU ms/s and one timer wake per second. Use the same build workload and report the spread when comparing future collectors.

### Releasing the renderer on close

The 0.2.2 desktop keeps the native window and capture selection, and destroys its ImGui context and Vulkan resources on close-to-tray. It recreates the renderer on the next open. With the same three-run method, hidden RSS fell to 20.68–22.08 MiB (median 20.93), idle CPU was 0.84 ms/s, and voluntary switches fell to 6.0/s. During builds the hidden process used 0.37 CPU ms/s and 4.74 switches/s at the median. Median build duration was 2.53 seconds (2.50–2.65). The separate 4.42-second GPU observation showed zero submissions and the process disappeared from the driver's client list.

Use 24 MiB RSS, 2 CPU ms/s, eight voluntary switches/s, zero submissions, and no active Vulkan device as the reference budgets after close-to-tray. Opening the window again pays the renderer initialization cost. Minimization keeps the visible session's resources available for immediate restoration.

A separate instrumented build pass recorded zero submissions for absent, sampler, cold tray and hidden tray. The visible stationary window submitted three frames during 2.52 seconds, and the scrubbed window submitted 74 during 2.62 seconds. These diagnostic builds are excluded from the timing table.

### Wayland input qualification

On 2026-12-07 the R-010 Release check repeated the default live tray measurement on Arch, in an isolated Plasma/KWin 6.8.4 Wayland session. Frame tracing was off. Three consecutive eight-second idle observations followed startup, and three followed the native close of a rendered window. The hidden window owned no open DRM or NVIDIA device descriptors at the end. A separate diagnostic replay recorded zero hidden frames.

| Live tray mode | CPU ms/s, three observations | Median RSS | Voluntary switches/s |
| --- | --- | ---: | ---: |
| Before first open | 1.15, 1.15, 1.05 | 9.81 MiB | 6.00 |
| After close-to-tray | 1.17, 1.18, 1.22 | 21.96 MiB | 6.00 |

The input fix adds a Wayland source when the window opens. It checks the pending event queue as part of the existing wait. Both idle modes remained within the reference budgets.
