# ProcGlass capture and rendering costs

Measured on 2026-12-13 on Arch Linux 7.3.8-zen1, i7-5820K (12 logical CPUs), RTX 3080 Ti, NVIDIA 620.85.02 and Plasma Wayland at 3840 × 2160, 119.88 Hz, 2× scale. The baseline is Clang Release 0.15.15 (`7c9ef18`). A CPU cost of 10 ms/s means 1% of one logical core. Timing thresholds are specific to this machine.

## Paired desktop and collector runs

The collector used 52–56% less CPU across the three modes. Its savings carried through to the tray and parked views. Following live, the app used 7.34 ms/s more CPU on average despite executing fewer userspace instructions. That absorbed most of the collector saving. The combined live change is small relative to the spread of the runs.

| Mode | App CPU ms/s | Collector CPU ms/s | Combined CPU ms/s | Change |
| --- | ---: | ---: | ---: | ---: |
| Tray before opening | 31.37 → 27.75 | 23.43 → 10.51 | 54.79 → 38.26 | −30.2% |
| Parked in history | 34.19 → 35.08 | 25.05 → 11.08 | 59.24 → 46.15 | −22.1% |
| Following live | 88.04 → 95.38 | 20.23 → 9.70 | 108.27 → 105.08 | −2.9% |

| Mode | Combined RSS MiB | Combined scheduled slices/s | App instructions, millions/s |
| --- | ---: | ---: | ---: |
| Tray before opening | 60.83 → 60.62 | 87.25 → 82.85 | 9.85 → 7.39 |
| Parked in history | 311.82 → 320.95 | 90.38 → 88.42 | 13.44 → 10.68 |
| Following live | 311.77 → 311.35 | 1,027.55 → 967.82 | 37.87 → 35.23 |

Compare `7c9ef18` (0.15.15) with `892ce89` (0.15.19). Both the desktop and the matching helper used Clang 23.1.5 Release. Each helper ran in manual mode on the same socket, once for each block of six fresh app launches. Run the baseline block, the updated block twice, then the baseline block again. Each block runs tray, parked, live, live, parked, tray. Allow five seconds to warm up and measure for eleven seconds per launch. The tables include all four observations per build and mode.

The desktop used 100 ms hardware and workload sampling, NVIDIA counters, animated transitions, a 30-second viewport and six tray graphs. A private D-Bus watcher accepted all six registrations. This isolates the app from Plasma's icon fetches. The tray used the ordinary Release app. For the 1800 × 1200 visible client a local test build kept the pointer outside the graphs. In parked mode it pinned the view one second back after four seconds. The GPU timestamp instrumentation below was off. The installed instance was closed.

The CPU totals sum app and helper scheduled time, including kernel execution charged to their threads. They exclude KWin, other clients, and I/O hooks running on behalf of other processes. RSS is the sum of both processes at the end of each run, including mapped graphics resources. Scheduled slices come from `/proc/PID/task/TID/schedstat`. `perf stat` counted app userspace instructions during ten seconds of each observation.

| Combined CPU ms/s, in run order | 0.15.15 | 0.15.19 |
| --- | --- | --- |
| Tray | 52.37 / 39.10* / 57.34 / 70.35 | 34.81 / 39.92 / 37.40 / 40.92 |
| Parked | 55.91 / 42.10 / 71.84* / 67.12 | 46.33 / 40.83 / 48.33 / 49.12 |
| Live | 104.69 / 86.77 / 122.26 / 119.36 | 105.65 / 86.28 / 119.41 / 108.98 |

An asterisk marks a helper timeout logged during a launch, including warm-up. Excluding both sides of each affected pair gives 60.02 → 37.71 ms/s in the tray and 55.04 → 45.43 ms/s parked. Neither live block logged a timeout. An earlier exploratory comparison using a packaged service on one side logged timeouts on both versions. It is excluded from the tables. These runs do not establish the timeout cause or a reliability improvement.

### Remaining live work

With validation disabled, a separate 24-second live `perf record -e cycles:u` on 0.15.19 collected 16k samples. The app executable accounted for 38.0% of sampled userspace cycles, libc 22.1%, NVIDIA's graphics library 19.9%, Wayland 6.6%, GLib 6.1% and D-Bus 2.4%. This profile excludes kernel time. Libraries include work invoked by ProcGlass, so these percentages cannot distinguish avoidable calls from necessary ones.

The largest individual first-party symbols were process identity resolution (3.25%), merging counters with metadata (2.39%) and copying subject records (1.93%). Each of queuing overlays, preparing mesh draws and selecting recorded peaks was close to 1%. A useful next experiment would measure time in the driver and system calls separately for sample frames and scroll-only frames, with simultaneous CPU clock readings. The data here cannot attribute the higher app CPU in the live comparison to one function.

## Collecting one snapshot per 100 ms

An initial 19-second perf recording of the installed collector (3,090 cycle samples) put 23% in `copy_from_kernel_nofault`, 12% in `bpf_iter_task_next`, and another 31% in `get_pid_task`, `pid_nr_ns` and `radix_tree_next_chunk` combined. The original task iterator found every thread by ID, filtered for leaders, then walked each leader's thread group to add its CPU time. Direct reads of task fields alone left that first walk intact.

Median kernel snapshot elapsed time from the two timestamps in each reply, in ms. Separate short diagnostic runs on a live desktop with 410–420 processes, 78 scans per baseline field set and 60 per prototype. The third row requested device I/O too. Its separate map drain and socket transport follow the second timestamp.

| Requested fields | 0.15.15 | Direct reads | Process walk + direct reads |
| --- | ---: | ---: | ---: |
| CPU | 1.616 | 1.553 | 0.381 |
| CPU and RSS | 1.936 | 1.961 | 0.695 |
| CPU, RSS, cgroups and device I/O | 1.986 | 1.930 | 0.834 |

0.15.16 uses one iterator trigger filtered to the helper's TID. Under RCU it enumerates process leaders, takes a task reference while measuring each group, and publishes at most 2,048 rows in an 81,928-byte libbpf mapping. The synchronous read must replace a sentinel count before the helper can send any rows. There is one extra bounded allocation at load, one longer RCU read section and no new per-process cache. The existing sequence checks, first-VMA RSS read, unavailable fields, omission flag, socket format and 100 ms cadence remain. Kernels unable to load or map the batch program can use the streaming RSS or CPU-only iterator.

Run `python3 tools/checkTaskIterator.py --samples 50` against the manual helper to compare process birth ticks and stable RSS against procfs, exercise changing field masks, and measure two worker threads against the process CPU clock. Run `python3 tools/checkDeviceIo.py --directory build` on a local disk for direct I/O and TCP/UDP loopback. The prototype matched 416 stable lifetimes and 181 RSS readings, measured 3.834 of 3.835 CPU seconds and passed the I/O probe. No other kernel versions were available for native testing.

## Joining samples to process metadata

A 22-second userspace cycles profile of the original tray app put 12.5% in merging BPF results, 11.3% in processing samples, 10.0% in identifying processes and 5.2% in checking retained identities. In 0.15.17 the merge collects first sightings and refresh candidates during the original lookup and copies metadata when the lifetime or discovery timestamp changes. Cgroup membership and numeric counters are still updated independently. Parent lookup uses 4,096 two-byte hints with sorted collision checks. A linear join pairs successive sorted lifetimes. Expired process identities only need pruning when a slot has actually retired.

An A/B/B/A tray run used the same batch collector for both apps, six icons on a private D-Bus watcher, hardware and workload sampling every 100 ms, NVIDIA counters available, five seconds of warm-up and 12 seconds of measurement. The installed instance was closed. `perf stat` counted userspace instructions and cycles during 11 seconds of each run.

| App | Instructions, millions | Cycles, millions | App CPU ms/s | RSS MiB | Scheduled slices/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.15.15 | 108.6 / 109.0 | 170 / 145 | 24.54 / 27.64 | 54.8 / 54.5 | 73 / 71 |
| 0.15.17 | 82.3 / 81.8 | 113 / 127 | 24.28 / 28.58 | 54.8 / 54.8 | 69 / 73 |

This removes 25% of userspace instructions for about 11 KiB of bounded hints and candidate storage. Total app CPU overlapped. A separate 14-second cycles profile including the kernel on the optimized app attributed 57% to kernel symbols and 15% to the NVIDIA module. The app still pays for OS reads and device queries. CPU and scheduled slices here are deltas summed over persistent threads from Linux `schedstat`. Slices are a scheduling proxy, not exact wakeups.

The final 0.15.16 helper also matched 429 stable lifetimes and 189 stable resident values, recorded 3.831 CPU seconds against 3.831, and accounted for 37,236 loopback bytes and 65,536 direct disk bytes each way. A separate 45-scan repeat measured a full-field median of 2.008 ms on the old helper and 0.931 ms on the new helper.

## Rendering the live timeline

0.15.18 uses the Vulkan attachment clear for the opaque canvas. Both the cached and fallback render passes use the same packed theme color. Cached commands include that color in their identity. Previously the pass cleared the surface and ImGui painted a second full-window rectangle over it. In addition, a scalar series now records its second indirect draw only when the visible samples wrap around the end of the ring. Entering or leaving a split range requires one new command recording per affected swapchain image.

The desktop had a user-wide LunarG override injecting Khronos validation, including into the installed app. In an initial 24-second live userspace profile, 22.2% of sampled cycles were in the validation library, 30.3% in the app binary, 19.5% in libc and 15.5% in NVIDIA's graphics library. These shares describe where cycles landed, including time inside libraries, and cannot predict how much CPU disabling validation saves.

Set `DISABLE_VK_LAYER_LUNARG_override=1` for the measurement processes and confirm the layer is absent from their memory maps. This leaves the desktop override intact. On the original Release app with a second installed instance open, a short live run with validation used 92 ms/s and about 1,321 scheduled slices/s versus 83–93 ms/s and 923–931 slices/s across two runs without it. Layer injection affects scheduling. The CPU times overlap.

For GPU diagnostics, a local instrumented Release link wrote top-of-pipe and bottom-of-pipe Vulkan timestamps bracketing the render pass in both command paths. Each swapchain image owned two queries, read after its existing fence, with a reported period of 1 ns. These measure the app's draw pass, excluding separate transfer commands, presentation and KWin. The timestamps, scripted input and tracing are absent from production builds.

A/B/B/A replay runs each started with 32 seconds of deterministic history, warmed up five seconds and measured ten seconds of scrolling at 1800 × 1200 physical pixels. The pointer stayed outside the plots. Unfiltered frame medians were 125, 65, 114 and 120 µs. Memory ran at 5,001 MHz for much of the second run, versus 810 MHz in the others. To reduce clock bias, group frames only when the two surrounding 200 ms clock readings agree on both frequencies. The table shows all shared replay groups with at least 20 frames on each side.

| Graphics / memory MHz | Frames before / after | Median before / after | Reduction |
| --- | ---: | ---: | ---: |
| 525 / 810 | 72 / 216 | 130.6 / 116.2 µs | 11% |
| 600 / 810 | 191 / 24 | 123.4 / 115.8 µs | 6% |
| 660 / 810 | 216 / 24 | 118.4 / 111.3 µs | 6% |

These short samples share a desktop and adjacent frames are correlated. Clock readings cannot resolve every transient. The result supports a modest draw-pass saving, with no reliable estimate for whole-device utilization or energy.

In separate 12-second real-data traces, the original and updated apps submitted 1,439 and 1,440 frames. Wayland reported 1,434 and 1,430 presentations, p95 spacing 8.406 and 8.420 ms. Five and eleven gaps respectively exceeded 13 ms. This sustained roughly 119 presented frames/s with occasional misses. Median draw time was 113.8 versus 111.3 µs at different median clocks. Both parked traces submitted zero frames for seven seconds while capture continued. The parked control pinned the timeline one second back after four seconds and kept the cursor outside the plots.

Vulkan validation under Xvfb with lavapipe reported no errors on deterministic replay. The check sampled the entire left margin of the canvas below the title bar at x = 0, y = 48…591. Both builds returned RGB `040509`, `f7f9fc`, then `040509` across two Ctrl+T transitions. The draw-plan regression covers split, contiguous and exact-end ranges.

## Publishing five minutes of workload history

Publishing to a visible reader previously walked the full frame ring even when all but one completed frame were already present. In 0.15.19 the writer checks the previous newest frame's globally unique ID and position against the revision delta. With a matching overlap it revisits the oldest frame for clipping, the previous newest frame for late data and all new frames. Other readers take the complete scan. Each reader still owns its data and the optimization adds no retained memory. Tray-only sampling skips this publication entirely.

A focused Clang 23.1.5 `-O3 -DNDEBUG` harness used 420 processes with owned command, executable, arguments and cgroup strings. It reserved sample capacity, filled 100 ms frames and warmed the destination before timing `publishTo` with the thread CPU clock. The runs alternated A/B/B/A, with results shown in execution order within each build. Static runs repeated the same publication 2,000 times. The last row appended a new frame before each of 3,000 publications and excluded append time.

| Publication | 0.15.18 µs/call | 0.15.19 µs/call |
| --- | ---: | ---: |
| 100 frames | 16.08 / 15.98 | 12.15 / 12.26 |
| 301 frames | 21.68 / 19.22 | 12.16 / 12.20 |
| 3,000 frames | 52.27 / 52.20 | 11.90 / 12.24 |
| Five minutes, one new frame | 53.03 / 50.57 | 13.96 / 14.48 |

At ten publications/s that last difference is about 0.38 CPU ms/s. The check covers clipping, early publication followed by more samples, wrapping, a delayed reader that misses a full ring and a different capture at the same revision.
