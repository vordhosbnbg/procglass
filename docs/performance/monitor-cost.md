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

The largest individual first-party symbols were process identity resolution (3.25%), merging counters with metadata (2.39%) and copying subject records (1.93%). Each of queuing overlays, preparing mesh draws and selecting recorded peaks was close to 1%. The [follow-up profile](#live-cpu-by-frame-type) separates driver and kernel work by frame type. It does not control CPU clocks. The data here cannot attribute the higher app CPU in the live comparison to one function.

## Live CPU by frame type

On 2026-12-13 the same Clang Release 0.15.19 desktop and collector were profiled after removing the user-wide validation override. The Vulkan loader stopped inserting Khronos validation and the benchmark processes had no validation library mapped. The display ran at 119.88 Hz with 2× scaling and the client covered 1800 × 1200 physical pixels. Hardware and workloads sampled every 100 ms, with the manual BPF helper, NVIDIA counters, six tray graphs on an isolated watcher, a stationary pointer outside the charts and animated live scrolling.

Two 24-second runs after six seconds of warm-up submitted 5,759 frames. Average CPU was 94.47 ms/s for the app and 10.99 ms/s for the collector, or 10.55% of one logical core combined. The following table measures the **main thread inside paint**. Other threads and time between paints are accounted for separately.

| Paint type | Count | Per second | Mean CPU µs | Median µs | p95 µs | CPU ms/s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Scroll only | 5,221 | 108.69 | 251 | 257 | 399 | 27.33 |
| New hardware or workload data | 538 | 11.20 | 430 | 473 | 560 | 4.82 |

Classification uses the accumulated causes at the start of paint. Of the 538 data paints, 423 combined hardware and workload changes, 58 had hardware alone and 57 had workload data alone. Separate notifications occasionally landed on opposite sides of a refresh. All the remaining paints were animation ticks alone. The extra cost of processing data during paint was about 179 µs per data paint, or 2.0 ms/s above an animation-only paint at every refresh. At a fixed refresh rate, replacing all 57 workload-only paints (370 µs mean) with ordinary scroll paints would recover about 0.14 ms/s before accounting for any deferred work.

| Mean main-thread CPU µs | Scroll only | New data |
| --- | ---: | ---: |
| Prepare timeline and chart overlays | 42.4 | 176.9 |
| Acquire swapchain image | 32.4 | 34.5 |
| Check acquisition and wait for image fence | 3.9 | 4.2 |
| Prepare UI and drawing plan | 18.0 | 22.4 |
| Record transfers when required and finish packet | 11.9 | 47.2 |
| Reset fence and submit | 60.8 | 64.2 |
| Damage, frame callback and bookkeeping | 8.2 | 7.5 |
| Present | 73.8 | 73.2 |

Acquire, fence, submit and present together used about 171 µs on a scroll paint and 176 µs on a data paint. Their combined wall times averaged 174 and 179 µs. Most of the time inside those calls was spent running. Waiting for the per-image fence alone accounts for under 0.5 CPU ms/s, and the fence protects resources reused by the CPU.

### Accounting outside paint

| Work | CPU ms/s |
| --- | ---: |
| Main thread, all paints | 32.15 |
| Main thread, snapshot publication and tray work | 3.52 |
| Main thread, remaining time including events and dispatch | 20.68 |
| Capture thread | 21.09 |
| Metadata worker | 3.85 |
| SDL Wayland cursor thread | 9.94 |
| NVIDIA update thread | 2.54 |
| Other app threads, including D-Bus | 0.71 |
| Separate BPF helper | 10.99 |

A local diagnostic link stored monotonic and thread CPU timestamps in a bounded shared mapping, with no logging during paint. Per-thread totals used Linux scheduler runtime deltas. The residual is the main-thread total less the timed scopes. Two separate 17-second controls with only the outer paint and snapshot timers measured 252 and 437 µs mean scroll and data CPU, respectively. All four timing runs had six registrations and no logged helper timeout. Scheduling and CPU frequency can change between runs. This accounting excludes Plasma, KWin and CPU charged to unrelated tasks.

### Driver and kernel work

A separate 29-second system and userspace cycle profile of the app collected 26,952 samples. Match each main-thread timestamp to the corresponding interval with the monotonic clock and weight each sample by its recorded period. Kernel execution including NVIDIA modules accounted for 55% of app cycles. For scroll paints, 29% landed in other kernel code, 10% in NVIDIA kernel modules, 28% in NVIDIA userspace, 20% in the app binary and 13% in other libraries. Data paints spent 24% in the kernel including NVIDIA, 22% in NVIDIA userspace and 37% in the app binary. These cycle shares are sensitive to CPU frequency and probe overhead.

A separate 14-second syscall trace covered 1,671 submitted frames. Every frame paid for the following operations on the main thread. The graphics request names match the installed DRM and NVIDIA 620.85.02 ioctl headers. Clock reads for the timing probes are excluded.

| Scope | Graphics requests per frame | Other recurring calls per frame |
| --- | --- | --- |
| Acquire | DRM timeline wait and NVIDIA get sync FD | Two close-on-exec descriptor duplications, two closes and one dup |
| Submit | NVIDIA semaphore surface fence wait | Two close-on-exec descriptor duplications and three closes |
| Present | NVIDIA export to sync object point | One close, one poll and one sendmsg |

These 17 calls recur even when the draw command buffer is reused. A wait request alone does not establish that the CPU blocked. Reducing the number of chart primitives cannot remove this synchronization sequence while continuing to acquire, submit and present one image per refresh through this driver path.

### Cursor thread experiment

The pinned SDL backend starts a Wayland cursor animation thread in `Wayland_InitMouse`. It polls the same display socket as the application, even with a stationary pointer. KWin advertised `wp_cursor_shape_manager_v1` version 2. A local test link used the existing compositor shape path and skipped starting the worker when this manager was present. No SDL checkout or production binary was modified.

In the 14-second baseline trace the cursor thread made 239 ppoll, 231 recvmsg and 442 futex calls per second. Without this worker, main-thread recvmsg calls rose from 247 to 469 per second and main-thread futex calls fell from 461 to 12 per second. The read work moved to the main thread. The extra reader and much of its coordination disappeared. The prototype syscall run logged a helper timeout, so use it to identify changes in the display path only.

Interleaved runs used the outer timers, six seconds of warm-up and 18 seconds of measurement. Order was ABBA BAAB, where A is stock and B is the local prototype. An asterisk marks a helper timeout during that launch. The seventh launch also received a burst of input. All runs are included.

| App | CPU ms/s in run order | Mean CPU ms/s | Scheduled slices/s | Submissions/s |
| --- | --- | ---: | ---: | ---: |
| Stock | 93.31\* / 65.65 / 76.26 / 65.36\* | 75.14 | 1,045 | 118.03 |
| Compositor cursor | 69.77 / 72.03\* / 65.04 / 75.39 | 70.56 | 486 | 118.73 |

The scheduling effect is consistent across the runs. CPU ranges overlap, so the 4.58 ms/s average saving is tentative. In separate seven-second Wayland feedback traces, stock presented 823 frames (p95 interval 8.496 ms, 19 intervals over 13 ms) and the prototype presented 842 (8.405 ms, none over 13 ms). These short traces show the prototype can sustain the target cadence. They cannot establish a lasting change in frame pacing.

The most promising experiment to carry forward is lazy cursor worker startup in SDL, limited to actual client-side cursor animation. A production change needs cursor and input checks, including resize, custom and animated cursors, fallback without the shape protocol and shutdown. A second target is the extra upload command buffer. The timing runs recorded one on 36.6% of scroll paints. In the shorter stock feedback trace 754 of 756 scroll paints reused draw commands, with no history or grid uploads, yet every one uploaded some overlay vertices. Measure replacing changing overlay geometry with per-image parameters, keeping the existing fallback and invalidation on content changes. The measured transfer and packet cost bounds the direct savings in that phase.


### Full 30-second viewport

A final pair warmed up for 34 seconds before measuring 24 seconds with the detailed phase timers. Both had all six graphs, validation off and no recorded helper timeout. The earlier runs include the period when the viewport was still filling.

| Metric | Stock | Cursor prototype |
| --- | ---: | ---: |
| App CPU ms/s | 93.22 | 79.09 |
| Helper CPU ms/s | 9.17 | 9.84 |
| Scheduled app slices/s | 952 | 482 |
| Frames submitted/s | 119.69 | 119.67 |
| Scroll-only CPU, µs/paint and ms/s | 287 / 31.10 | 254 / 27.67 |
| New-data CPU, µs/paint and ms/s | 470 / 5.24 | 436 / 4.72 |

On stock, the 2,606 scroll paints averaged 55.7 µs preparing charts, 18.4 µs for UI and draw plans, 30.4 µs in transfer recording and packet cleanup, 173.9 µs in acquire, fence, submit and present, and 8.1 µs in remaining bookkeeping. The corresponding 268 data paints averaged 210.9, 23.4, 49.2, 179.3 and 7.3 µs. Together the Vulkan calls accounted for about 20.9 CPU ms/s.

An extra command buffer was needed on 94.8% of stock scroll paints and 64.0% with the prototype. Live histories and CPU clocks varied between launches. This pair demonstrates the cost of the full viewport and the range of transfer work. It cannot isolate the effect of the cursor thread on painting.

### Lazy Wayland cursor startup

On 2026-12-13, 0.15.20 moved worker creation to the first client cursor with multiple frames. System shapes and static images need no dedicated reader. After a client animation starts, its worker stays until SDL shutdown, even if the pointer becomes stationary. A failure leaves the callback on the main queue, where animation depends on event pumping.

These are interleaved Clang Release runs of the [live workload](#live-cpu-by-frame-type), with outer paint markers to count submissions. Each had five seconds of warm-up and 13 seconds of measurement. The first launch logged a helper timeout. All four are included.

| Version in run order | App CPU ms/s | Helper CPU ms/s | App slices/s | App RSS MiB | Submissions/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.15.19 | 103.12 | 18.37 | 920 | 310 | 118.50 |
| 0.15.20 | 92.35 | 11.27 | 445 | 349 | 119.92 |
| 0.15.20 | 90.41 | 10.27 | 485 | 310 | 119.83 |
| 0.15.19 | 96.22 | 10.87 | 950 | 310 | 119.89 |

In a separate 10-second perf syscall count on each unmodified binary, the cursor reader disappeared. Across all app threads, ppoll fell from 1,028 to 787/s and futex from 1,181 to 337/s. Poll stayed at 399/s and recvmsg at 490/s. The repeatable effect was fewer scheduled slices. CPU varies with load and clocks. One of four earlier trials without submission counts had only 2.2 ms/s of main-thread CPU on 0.15.19, so those trials could not establish comparable rendering activity.

The [cursor probe](../DEPENDENCIES.md) passed on isolated KWin at 100% and 150%, including pointer leave and re-entry, resize, static and animated custom images, animation while sleeping, hide, reopen and shutdown. A local link suppressed the shape protocol and another forced first worker startup to fail. Both buffers cycled on the default queue with pumping after failure and on the worker without pumping after retry. The full Plasma tray check passed in a private KWin session including hidden capture without submissions, icon toggles, minimize, restore and quit. On the physical desktop the same script timed out waiting for restoration with both versions. The physical comparison covers normal live use, without a successful automated restore check there.

### Resident peak connectors

On 2026-12-13, a 13-second 0.15.20 diagnostic after 33 seconds of warm-up tagged each overlay rebuild by kind and reason on the [live workload](#live-cpu-by-frame-type). Of 137,768 overlay bytes on animation-only ticks, 120,428 came from 1,309 changes in line extent. Each 92-byte update could require recording an extra command buffer. Changing peak text cost 10,580 bytes, background resizing 1,368, color changes 452 and rebuilding subsequent slots after a size change 4,940. No ruler text changed in that window. Tick translation and clipping reuse the text geometry until a label enters, leaves or changes. Readouts used a separate buffer on 112 of 1,379 ticks. An animation tick can cross an observation boundary and change visible values between capture notifications.

0.15.21 keeps the four textured stroke vertices, indices and atlas coordinates resident. A changing connector uses endpoints and two antialiasing normals in the existing 176-byte fenced draw entry. No extra GPU buffer or larger per-frame copy is needed. A slot retains two endpoints and an optional tag on the CPU, increasing the x86-64 slot from 224 to 240 bytes, or 10 KiB extra for 640 active slots. The 512 KiB geometry limit is unchanged. Other stroke topologies, changed style, text, atlas and layout still rebuild as needed. When the cached draw is unavailable the stock backend receives freshly materialized lines.

Interleaved Clang Release diagnostics (ABBA) used 32 seconds of prefilled deterministic replay, 100 ms hardware, six graphs, three chart and three thermal peaks per row, animations on, and no pointer input. Each launch measured 17 seconds after six seconds of warm-up on physical KWin at 119.88 Hz, 1800 × 1200 pixels. Timings include tracing and per-image Vulkan timestamp queries. GPU times cover the draw pass only. The table shows means over all submitted paints of each type, including real content changes.

| 0.15.20 → 0.15.21 | Animation tick alone | New data |
| --- | ---: | ---: |
| Paints | 3,738 → 3,736 | 340 → 340 |
| CPU µs/paint | 378 → 358 | 483 → 459 |
| Transfer recording and packet cleanup µs/paint | 19.0 → 6.8 | 47.7 → 44.5 |
| GPU draw µs/paint | 30.69 → 30.00 | 30.69 → 30.07 |
| Draw commands reused | 3,687 → 3,685 | 330 → 330 |
| Extra command buffer | 39.30% → 7.23% | 100% → 100% |
| Overlay bytes/paint | 272 → 231 | 1,131 → 1,094 |
| Parameter bytes/paint | 20,727 → 20,728 | 20,675 → 20,675 |

Of the moving ticks reusing all six unchanged rows, 1,167 of 3,395 previously uploaded overlays. **All 3,391 after the change had zero overlay bytes and zero transfer recordings**, including 3,194 using line parameters. Every remaining animation tick with a transfer or overlay upload also updated numbers. Two ticks used full fallback. The two builds presented 4,076 and 4,077 frames respectively, p95 intervals 8.401 and 8.396 ms, four intervals over 13 ms each. A separate one-peak replay rarely changed connector lengths in the measured window. It already had zero overlay uploads on unchanged rows before the change.

A second ABBA comparison used the live source with one peak of each kind, six tray icons and 100 ms BPF scans, 34 seconds of warm-up and 16 seconds per run. Timers were in memory without frame logging or GPU queries. App CPU in order was 73.52, 84.33, 83.42 and 85.12 ms/s, helper CPU 9.21, 9.60, 9.75 and 10.00 ms/s. The first launch logged two helper timeouts. Submissions ranged from 119.3 to 119.9/s, scheduled app slices from 455 to 462/s and RSS from 322 to 359 MiB. The extra-buffer rate on scroll fell from 15.24% to 8.38%. Mean paint CPU rose from 267 to 285 µs for scrolling and 421 to 481 µs for new data. The live histories, helper behavior and CPU clocks varied. These runs show a reduction in recording work without establishing a whole-app CPU saving.

The headless overlay test checks 160 positions against ImGui, including a zero-length connector, fallback and changes to text, ink and antialiasing. On Xvfb with lavapipe and validation enabled, a warm-up launch avoided different startup sampling gaps. At 339 matching replay timestamps, 335 whole-window captures were byte-identical. The other four differed at one to six pixels by one level per 8-bit channel. Private KWin at 150% negotiated a 1350 × 900 buffer, with 255 frames using line parameters and 202 handling pointer input in a 375-frame trace. No Vulkan validation errors were observed. Fractional scaling was virtual. Native Windows drawing was untested.

See the [0.16.0 live scrolling report](live-scrolling.md) for the event-loop changes, group comparison and capture stalls on the physical display.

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

The original comparison set `DISABLE_VK_LAYER_LUNARG_override=1` for the measurement processes and verified the library was absent from their memory maps. The desktop override was removed before the follow-up profile. On the original Release app with a second installed instance open, a short live run with validation used 92 ms/s and about 1,321 scheduled slices/s versus 83–93 ms/s and 923–931 slices/s across two runs without it. Layer injection affects scheduling. The CPU times overlap.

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
