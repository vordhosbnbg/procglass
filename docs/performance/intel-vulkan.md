# Vulkan on Intel HD Graphics 4600

**The six-row live timeline sustained 60 frames/s at 2× scale.** With 30 seconds in view, the median GPU draw took 6.37 ms of the 16.67 ms refresh interval. Moving the pointer across the plots raised it to 6.69 ms. Pausing or hiding the timeline stopped submissions while capture continued. The clearest opportunity to save GPU work is to avoid drawing twice for a single sampling interval when animation is off.

## Live timeline

On 2026-12-28 we ran ProcGlass 0.18.53 at `c59ca37` with `linux-clang-release` and Clang 23.1.7. The [Haswell system](intel-haswell.md) ran Arch Linux 7.3.11-zen1-2-zen, i915 and Mesa HasVK 26.3.3. Mesa warns that Haswell Vulkan support is incomplete. The physical display was asleep. A private KWin 6.8.4 Wayland session provided a virtual 60 Hz output and used the actual HD 4600 for ProcGlass. The 900 × 600 logical window ran at 1× on a 2560 × 1600 output and 2× on a 3840 × 2160 output. The session had no tray host.

We first ran the unmodified Release app with `PROCGLASS_TRACE_FRAMES=1` and `--show-window`. At each scale, seconds 34–49 had 900 presentations, 150 hardware samples, no discarded frames and no gaps longer than one refresh. Median paint time at 2× was 266 µs. Earlier in that 2× session there were 30 presentation gaps over 25 ms, with a longest gap of 50 ms. The steady window alone misses those stalls.

The following numbers come from one instrumented live run per scale. Both used the stock socket-activated collector, 100 ms hardware and workload capture, and the default six graphs. A second client sampled the [shared Intel events](../BPF-COLLECTOR.md#integrated-intel-gpu-events) at 100 ms. No synthetic GPU submission was used at startup.

| Phase | Presented frames/s | Median draw | p95 draw | Draw time per second |
| --- | ---: | ---: | ---: | ---: |
| Follow live, 1× | 60.0 | 2.95 ms | 3.42 ms | 178 ms |
| Move pointer, 1× | 59.9 | 3.05 ms | 5.41 ms | 196 ms |
| Follow live, 2× | 60.0 | 6.37 ms | 7.37 ms | 394 ms |
| Move pointer, 2× | 60.0 | 6.69 ms | 7.73 ms | 407 ms |
| Follow live without animation, 2× | 20.0 | 8.98 ms | 11.24 ms | 177 ms |
| Paused or hidden, either scale | 0 | — | — | 0 ms |

We measured seconds 34–45 of following live, 47–55 of scripted horizontal pointer sweeps, 57–64 without animation, 66–72 paused one second behind live, 74–80 hidden, and 83–88 following live after reopening. Each stationary window received 60 hardware samples. Hiding released the renderer. Reopening restored 60 frames/s at both scales.

At 2×, all 660 steady frames reused recorded commands and showed distinct time ranges. There were no full layout passes or ImGui allocations. Median host time from paint entry through presentation return was 238 µs, including 36 µs in image acquisition, 5 µs waiting on the image fence and 96 µs submitting. These are elapsed times. KWin reported a median 21.06 ms from paint entry to presentation, including time queued for a refresh. The pointer sweep triggered 160 layout passes in eight seconds and still delivered 60 frames/s.

**Animation off.** The 2× trace had 70 hardware paints and 70 workload paints in seven seconds. The second paint followed the first by a median 13.79 ms at the same viewport position, with a median 16 bytes of new history. The [desktop event loop](../../src/app/Desktop.cpp) can paint each publication independently. The workload paints uploaded new data, so simply skipping them could omit a reading. The median sampled GPU clock fell from 350 to 200 MHz, so individual draws took longer while total draw time fell 55%. Device-wide graphics power averaged 1.69 W during scrolling, 0.97 W with animation off and under 0.01 W while hidden in this run. These readings include the compositor and any other GPU clients.

## Frame pacing during compilation

A separate 2× live run measured elapsed paint time and render-thread CPU time with `CLOCK_THREAD_CPUTIME_ID`. Starting at second 44, eight workers compiled first-party source files using the Release compilation database and a temporary output directory. We stopped assigning work after 21 seconds. The 31 compilations finished in 26.56 seconds.

| Window | Presentations | p95 GPU draw | p95 elapsed paint | p95 paint CPU |
| --- | ---: | ---: | ---: | ---: |
| Before compilation, seconds 34–43 | 540 / 540 | 7.66 ms | 0.45 ms | 0.44 ms |
| During compilation, seconds 45–64 | 1,138 / 1,140 | 7.41 ms | 2.36 ms | 0.68 ms |
| After compilation, seconds 71–78 | 420 / 420 | 7.81 ms | 0.52 ms | 0.51 ms |

Two presentation intervals spanned two refreshes during compilation. The slowest paint took 21.77 ms elapsed and 0.67 ms of thread CPU time. Its draw took 6.45 ms. The longest GPU draw during the measured load was 7.55 ms. Time spent waiting or off CPU grew under contention. This run did not reproduce the earlier 50 ms gaps or distinguish scheduling delay from blocking.

## What costs GPU time

Two deterministic replay runs per viewport at 2× used the same six-row layout. We prefilled history, warmed up for three seconds, then measured seven seconds. We ran the viewports in opposite orders. All six windows presented at 60 frames/s.

| Visible history | Median draw in each run | Median scalar instances per frame |
| --- | ---: | ---: |
| 5 seconds | 5.58 / 5.57 ms | 152 |
| 30 seconds | 5.79 / 5.79 ms | 857 |
| 5 minutes | 6.07 / 6.03 ms | 1,417 |

The [plot preparation](../../src/app/HardwarePlot.cpp) groups dense intervals by available width. Drawing ten times the history added about a quarter millisecond to the median draw at this window size.

To isolate the cost of drawing pixels, a second diagnostic re-recorded the same [drawing commands](../../src/app/CachedDrawing.cpp) for each frame of the 30-second replay. It rotated through six variants in forward and reverse order. Each variant had 136–141 observations in a 14-second window per run. The second run had nine presentation gaps over 25 ms during the last second, including host paints over 40 ms. We retained those frames. All included the canvas clear and store. The timings overlap and should not be added.

| Commands in the pass | Median draw in each run |
| --- | ---: |
| All indirect draws | 5.93 / 5.81 ms |
| Equivalent direct draws | 5.88 / 5.79 ms |
| All draws clipped to one pixel each | 2.47 / 2.46 ms |
| Mesh draws, including UI, labels and grid | 4.57 / 4.50 ms |
| Scalar chart draws | 2.66 / 2.66 ms |
| Clear and store only | 1.73 / 1.70 ms |

Clipping most pixels saved more time than switching away from indirect draws. In a separate pair with ordinary command reuse, the complete replay took 5.80 and 5.78 ms. During live scrolling the driver received partial presentation rectangles on 330 of 660 frames. The render pass still cleared and drew the complete window. Median draws with and without those rectangles were 6.41 and 6.33 ms. The rectangles tell the compositor what changed and do not limit application drawing.

## Measurement and next steps

The diagnostic used [the existing render-pass timing method](monitor-cost.md#rendering-the-live-timeline). Per-image Vulkan timestamps bracketed the render pass in both command paths. We read the 36-bit results after the existing image fence, using the reported 80 ns timestamp period. The interval excludes separate upload commands and compositor work. It measures elapsed GPU time across the pass, including possible waits. Wayland presentation feedback supplied the displayed cadence. Separate replay runs with the Khronos validation layer reported no Vulkan errors.

The [sampled engine counter](intel-haswell.md#idle-i915-timer-interrupts) can miss short frames. During seconds 5–15 of the 1× run, render busy advanced in only nine of 99 intervals and averaged 0.66%. Vulkan timestamps covered 116 ms of draw time per second in the same window. Use the timestamps for this application and treat the device counters as context.

The first experiment worth trying is to combine closely spaced hardware and workload paints when animation is disabled. Preserve both observation times, bound the wait for a late reply, and keep pointer input responsive. For smooth scrolling, measure the benefit of redrawing fewer static pixels against the memory and synchronization cost of retaining them. Physical scan-out, higher refresh rates and other Intel GPUs remain untested. This investigation changes no shipping renderer or collector code.
