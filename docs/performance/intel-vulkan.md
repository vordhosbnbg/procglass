# Vulkan on Intel HD Graphics 4600

**The six-row live timeline sustained 60 frames/s at 2× scale.** In the original profile with 30 seconds in view, the median GPU draw took 6.37 ms of the 16.67 ms refresh interval. Moving the pointer across the plots raised it to 6.69 ms. Pausing or hiding the timeline stopped submissions while capture continued. The [background change in 0.18.54](#avoiding-duplicate-background-fills) reduced median draw time by 20% in a paired 2× replay. In a separate 2× comparison against 0.18.56, [reusing stationary pixels](#redrawing-only-the-scrolling-region) saved 19% of total draw time.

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

The [animation-off follow-up](#combining-hardware-and-workload-updates) measured the time between the two publications and tested a bounded wait for the second one.

## Avoiding duplicate background fills

On the 1800 × 1200 replay, the old pass cleared 2,160,000 pixels to the canvas color, then shaded 901,538 of them again with opaque grid backgrounds. The six visible rectangles were 946 pixels wide. Five were 165 pixels tall and the last was clipped to 128 pixels.

In 0.18.54 the [cached drawing commands](../../src/app/CachedDrawing.cpp) clear the gaps around those rectangles to the canvas color. Each plot gets a solid clear at its original place in the draw order. A [one-unit mesh border](../../src/app/VulkanGrid.cpp) preserves fractional edges. At 2× the border covers 24,536 pixels, leaving **877,002 fewer background pixel writes per frame** or 28.6% of the previous background work. These are geometric counts for the canvas and plot backgrounds. They exclude series, grid lines, labels and other UI, and do not measure memory traffic. Through 0.18.56 every frame still initialized the entire window at native resolution.

The [alternate render pass](../../src/app/Swapchain.cpp) initially ran only on integrated Intel graphics. Since 0.18.56 the cached renderer uses it on any GPU with an eight-bit RGBA or BGRA UNORM surface. If creating the alternate pass fails, the renderer keeps the full clear. Changing the attachment load operation keeps the existing [framebuffers and pipelines compatible](https://docs.vulkan.org/spec/latest/chapters/renderpass.html#renderpass-compatibility). The draw plan records at most 35 plot rectangles. Changes to bounds, color or draw position invalidate the recorded commands for that image. Translucent, overlapping or out-of-order plots can keep their complete mesh. The ordinary ImGui path still clears the full canvas. The split adds four small quads per eligible grid on rebuild, one canvas clear command and one clear per eligible row. It needs no additional image.

### Paired replay measurements

On 2026-12-28 we compared 0.18.53 at `7c6b8d3` and 0.18.54 on the same HD 4600, using `linux-clang-release`, the timestamp diagnostic above and the same two private KWin output sizes. Each scale ran in old, new, new, old order with a prefilled 30-second history and a stationary pointer. Each run warmed for three seconds before seven measured seconds. The table pools the two windows per version and scale. The timestamps are grouped by paint start. Presentation feedback is grouped by display time.

| Scale | Version | Timed passes | Median GPU draw | p95 GPU draw | Mean draw time per second |
| --- | --- | ---: | ---: | ---: | ---: |
| 1× | 0.18.53 | 840 | 2.04 ms | 2.36 ms | 124 ms |
| 1× | 0.18.54 | 840 | 1.90 ms | 2.20 ms | 116 ms |
| 2× | 0.18.53 | 840 | 5.59 ms | 6.49 ms | 345 ms |
| 2× | 0.18.54 | 838 | 4.48 ms | 5.22 ms | 276 ms |

Both versions presented 420 frames in each seven-second window with no intervals over 25 ms. Median GPU draw fell 6.7% at 1× and 19.8% at 2×. At 2× the old run medians were 5.58 and 5.59 ms, and the new ones were 4.47 and 4.50 ms. The grid uploads in the first 2× layout grew from 5,520 to 7,728 bytes across two layout passes. Steady scrolling reused the grid meshes.

An unrelated compile overlapped these runs. At 2× the median host interval for preparing a submission after the image fence was 15–16 µs before and 18–22 µs after. Traced application CPU was 41–45 ms/s before and 35–46 ms/s after. The last resident set sample in each window was 27.6–27.7 MiB before and 28.0–28.3 MiB after. These short intervals leave the CPU and memory differences uncertain.

For image checks we held replay at 32.1 seconds and compared the full RGB swapchain captures of frames 16 and 31. Dark, light, pointer inspection and a wider 1129 × 752 window matched byte for byte at 1×, 1.25× and 2×, including the 1411-pixel-wide fractional surface. The Khronos layer with synchronization validation reported no errors in separate stock and instrumented Release runs.

The first 2× live comparison exposed a fallback. The baseline reused all 660 commands in seconds 34–45. In 0.18.54 the renderer stayed on the full ImGui pass for 2,777 consecutive submissions until pointer movement caused a layout. We excluded this comparison from the speedup estimate. After reopening, the app reused all 300 commands in seconds 83–88 and drew in 5.22 ms at the median. Both paused and hidden windows submitted zero frames. In three of four more short launches an old font texture was waiting for destruction with its unused frame count stuck at one.

### Returning to cached drawing after font atlas growth

ImGui can replace its font texture as the first live measurements introduce new glyphs. The [Vulkan backend](../../external/imgui/backends/imgui_impl_vulkan.cpp) waits for enough unused frames before destroying the old texture. [ImGui](../../external/imgui/imgui_draw.cpp) advances the counter during `NewFrame` and removes the destroyed texture on a subsequent frame. A retained scroll skips both steps. As long as that texture remains on the list, the [draw plan](../../src/app/VulkanUi.cpp) declines the frame and the entire canvas is cleared again.

In 0.18.55 the [renderer](../../src/app/TimelineRenderer.cpp) requests layout on the next scheduled paint while a texture is retiring. This allows a few extra startup layouts, leaves destruction with the backend and adds no timers or submissions. The decision applies to all Vulkan devices. An [ImGui regression test](../../tests/OverlayTest.cpp) forces the atlas to grow after upload, checks three frames of deferred destruction and verifies the return to normal drawing after removal.

On the HD 4600, a temporary 2× Release replay forced growth of the 512-pixel atlas after three submissions, followed by two ordinary layouts in both runs. With the new layout request disabled, the unused count stayed at two and **0 of 180 frames** used the cached path from seconds 1–4. Enabling it took two additional layouts in the first second, advanced the count to three, removed the old texture and gave **179 of 180 frames** on the cached path, including 173 command reuses. Both runs and four short live launches passed Khronos synchronization validation. All 24 RGB comparisons against 0.18.53 still matched.

In a subsequent 90-second live run on the same 2× virtual output with the socket-activated collector, seconds 34–45 presented 660 frames at 60 Hz with 660 command reuses, 110 samples, no layout passes and no ImGui allocations. Median GPU draw was 5.07 ms and p95 was 5.89 ms. The pointer sweep sustained 60 frames/s with a 5.56 ms median. Paused and hidden intervals each took 60 samples with zero submissions. Reopening restored 60 frames/s.

The live runs had different system load and capture timing. The last run showed 646 distinct right-edge timestamps in those 660 frames, with 14 repeated positions on sample arrivals. Traced application CPU was 64 ms/s versus 35 ms/s in the earlier 0.18.53 live run. Use the paired replay for the GPU comparison. The live checks establish that the optimized path ran, and leave the CPU effect under matched load open. Physical scan-out, higher refresh rates, other Intel generations and Windows remain unverified.

### Enabling plot clears across GPU vendors

We compared 0.18.55 and 0.18.56 with the six-row, 30-second replay on private KWin at 1.25× using `linux-clang-release`. At 1125 × 750, Mesa lavapipe went from zero to six plot clears, skipping the initial canvas clear over 347,510 pixels. The HD 4600 used the same six rectangles in both builds. Khronos synchronization validation was clean on both drivers.

On lavapipe, full-window RGB captures at frames 10 and 20 matched byte for byte between the builds in dark mode, light mode, pointer inspection and the wider window. This checks rendering on a software Vulkan implementation. The timing results above apply to the HD 4600. NVIDIA hardware still needs a paired run to measure how the extra clear commands compare with its full-surface clear.

## Redrawing only the scrolling region

In 0.18.57 the [cached renderer](../../src/app/CachedDrawing.cpp) can leave the title, margins and readouts in place while the plots and ruler move. This works across vendors on the existing Wayland incremental-present path with an unclipped, unrotated RGBA or BGRA UNORM swapchain. The [per-image checks](../architecture/0003-chart-rendering.md#reusing-stationary-pixels) allow a smaller render area only when the image already contains the current layout and readings. Inspection, selection, zoom, stacked graphs and settings use full draws. Setting `PROCGLASS_FULL_WINDOW_DAMAGE=1` disables both partial redraws and presentation hints.

On 2026-12-28 we repeated the [paired replay](#paired-replay-measurements) on the HD 4600 with `linux-clang-release`, comparing 0.18.56 at `8d611e3` and 0.18.57. The diagnostic recorded which of the two command buffers ran. We kept the same 30-second history, 100 ms observations, private KWin outputs and seven measured seconds per run after three seconds of warm-up.

| Scale | Version | Partial / timed passes | Median GPU draw | p95 GPU draw | Mean draw time per second |
| --- | --- | ---: | ---: | ---: | ---: |
| 1× | 0.18.56 | 0 / 839 | 1.91 ms | 2.22 ms | 117.2 ms |
| 1× | 0.18.57 | 501 / 839 | 1.60 ms | 2.03 ms | 103.9 ms |
| 2× | 0.18.56 | 0 / 840 | 4.52 ms | 5.25 ms | 278.9 ms |
| 2× | 0.18.57 | 502 / 840 | 3.29 ms | 5.17 ms | 226.5 ms |

Both versions presented 420 frames in every window with no intervals over 25 ms. Total draw time fell **11.3% at 1× and 18.8% at 2×**. The smaller render area covered 1006 × 1133 pixels of the 1800 × 1200 window, leaving 47.2% untouched. In each 2× run, the partial draws took 3.13 ms at the median and the full draws took 4.49 ms. Full redraws still dominate the 95th percentile. The table covers the complete repeat after a busy initial trial in which the second 1× pair dropped to 56.4 frames/s with partial drawing and 54.9 frames/s with full drawing.

The cost is one extra command buffer per eligible swapchain image, recorded on first use. Both variants share one set of parameters and require no extra raster image. At 2× the renderer reused commands on 413 of 420 frames in each run, down from 416. Median host preparation after the image fence took 10 µs before and 10–11 µs after. Traced process CPU measured 29–30 ms/s before and 30–32 ms/s after. The final resident set samples were 28.3 MiB before and 28.4–28.5 MiB after. The intervals are too short to resolve small CPU and memory differences.

With the live collector at 2×, seconds 34–45 had 110 samples and 660 presentations at 60 Hz in each version. The new build redrew the smaller area on 260 frames, compared with about 60% of frames in replay. The median was 3.67 ms for those draws and 5.00 ms for the 400 full draws. Across the window the median barely changed, from 5.01 to 4.96 ms, while total draw time went from 309 to 276 ms/s. The two live runs differed in system load and capture timing. The replay gives the more controlled comparison.

All 660 live draws in 0.18.57 reused commands and showed distinct positions with no layouts or ImGui allocations. Pointer inspection used full draws for all 480 frames at 60 Hz. With animation off, 70 samples still resulted in 140 full draws at 70 distinct positions. Pausing and hiding each took 60 samples with zero submissions. Reopening restored 60 frames/s.

For the image check, a deterministic replay advanced the display clock by 1/60 s per submission and delivered a new observation every sixth submission. We compared full-window RGB captures with forced full drawing across reading changes, pointer entry and exit, and a switch to the light theme. The HD 4600 matched all 29 frames at each of 1×, 1.25× and 2×. Another 32 frames matched across two 2× window resizes, including the first frame after each swapchain rebuild. Lavapipe matched all 29 frames at 1.25×. Khronos synchronization validation was clean on both drivers. These runs used virtual outputs. Physical presentation, higher refresh rates, other hardware including NVIDIA, and Windows remain unverified.

## Combining hardware and workload updates

The [Linux recorder](../../src/collect/linux/CpuRecorder.cpp) can publish hardware while an active BPF helper is processing a request. Previously, with animation disabled, the desktop drew immediately and drew again with the reply. The median time between the two desktop notifications was only 0.60 ms in the control runs below. Waiting for the next Wayland frame callback after the first draw often accounted for most of the gap between draws.

Since 0.18.58 the recorder has published a pending-reply flag with the snapshot. The [desktop](../../src/app/Desktop.cpp) updates the tray immediately. A settled live view with animation off gives a hardware-only draw a [deadline](../../src/app/PendingFrame.hpp) on the existing timer. The initial 5 ms limit covered the control runs’ 2.67 ms p95 notification gap. Version 0.18.59 [raised the limit to 10 ms](#comparing-5-ms-and-10-ms-reply-limits) to include more late replies. The desktop continues processing events. Input, a window change or the reply can release the draw sooner. The original deadline survives extra wakes and time already spent waiting for the display counts toward it. A timeout paints the available hardware and a late publication can still update the window. Observation times and capture schedules are unchanged.

### Live measurements with animation off

On 2026-12-28 we compared 0.18.57 at `b302053` with 0.18.58 in old, new, new, old order. We used `linux-clang-release`, the HD 4600 and private 60 Hz KWin output at 2×, an 1800 × 1200 window with the six default charts, a stationary pointer and 100 ms hardware and BPF capture. A diagnostic disabled transitions and recorded render-pass timestamps and Wayland presentation feedback. Each run lasted 46 seconds. The table covers seconds 34–45 with 30 seconds in view.

| Version and run | Hardware / workload observations | Draws | Combined draws | GPU draw time per second | Median time to show both updates |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.18.57 first | 110 / 110 | 220 | 0 | 146.7 ms | 28.6 ms |
| 0.18.58 first | 110 / 110 | 115 | 105 | 81.1 ms | 13.6 ms |
| 0.18.58 second | 110 / 110 | 113 | 107 | 80.8 ms | 15.1 ms |
| 0.18.57 second | 110 / 110 | 220 | 0 | 163.7 ms | 39.5 ms |

Across the two windows per version, the new build combined **212 of 220 pairs**. All eight late replies received separate draws. GPU draw time fell from 155.2 to 81.0 ms/s, a **48% reduction**. All four windows showed 110 distinct timeline positions with no presentation discards, layout passes or ImGui allocations. During seconds 5–15 while the history was filling, the two runs together went from 400 to 205 draws for the same 200 hardware positions.

Time to show both updates runs from the desktop hardware notification to the presentation of the last draw for that sample. Its pooled median fell from 39.4 to 15.0 ms and p95 from 44.8 to 30.6 ms. The trade-off is that painting the hardware started later, a median of 1.24 ms after notification versus 0.04 ms. The p95 time to first presentation rose from 28.1 to 30.2 ms. The phase of sampling relative to refresh varied between runs.

### CPU cost without frame tracing

The instrumented runs showed variable process CPU, 25.7–29.4 ms/s before and 29.4–37.6 ms/s after. For a separate check, a single 0.18.58 Release process ran without frame tracing or GPU queries. After 32 seconds of warm-up, a temporary switch disabled, enabled, enabled and disabled the wait in eight-second blocks, repeating that sequence twice. We read the process and main-thread CPU clocks at the boundaries and sampled the helper service’s CPU accounting and KWin’s process ticks separately.

| Mean across four blocks | Wait disabled | Wait enabled |
| --- | ---: | ---: |
| Draws/s | 20.0 | 10.2 |
| Desktop main thread | 13.0 ms/s | 9.6 ms/s |
| Whole app including the main thread | 24.7 ms/s | 22.4 ms/s |
| Helper | 7.3 ms/s | 7.9 ms/s |
| Private KWin | 11.9 ms/s | 6.9 ms/s |
| Main-thread context switches/s | 54.5 | 40.5 |

Main-thread CPU fell in both sequences. Whole-app and helper CPU varied across blocks, so the smaller differences there are less certain. Mean resident set samples were 56.6 MiB in both modes as history grew. Context switches include preemption and are only a proxy for wakeups.

### Timing and fallback checks

A separate diagnostic delayed each helper publication by 14 ms. All 40 hardware updates drew before the reply, with a median wait of 5.14 ms including timer dispatch. All 40 replies then drew separately. Injecting pointer motion 1 ms into each wait shortened the median to 1.09 ms. With X11 through Xwayland and ordinary helper timing, 39 of 40 update pairs combined. Hardware-only, procfs, missing-helper fallback and replay controls all started drawing within 0.1 ms of the notification in the measured windows.

On Wayland, a short session presented 60 frames/s during animated scrolling and a pointer sweep, 10 frames/s after disabling animation, zero frames during pause and while hidden, and 60 frames/s after reopening with animation enabled. Each two-second parked window still received 20 hardware observations. These checks used private virtual outputs. Physical presentation, other GPUs and Windows were not tested.

### Comparing 5 ms and 10 ms reply limits

On 2026-12-28 a temporary `linux-clang-release` diagnostic at `a803380` varied the deadline within one process on the same 2× HD 4600 setup with animation off. After 32 seconds of warm-up, it cycled through 5, 10, 10, 5, 10, 5, 5 and 10 ms in two-second blocks four times. Each limit covered 320 hardware observations and 320 BPF scans. The limit caps the extra wait for a reply. The draw can start as soon as the reply arrives.

| Metric | 5 ms | 10 ms |
| --- | ---: | ---: |
| Combined pairs | 311 / 320 | 320 / 320 |
| GPU draw time per second | 77.8 ms | 75.5 ms |
| Median time to start painting | 0.73 ms | 0.83 ms |
| p99 time to start painting | 5.25 ms | 7.51 ms |
| Median time to show both updates | 14.09 ms | 14.17 ms |
| p99 time to show both updates | 47.30 ms | 31.11 ms |

Times start at desktop notification. Both limits displayed all 320 positions. The longer wait avoided nine extra draws and cut total GPU draw time by 3% in this run. The GPU difference varied across the four cycles, with one cycle slightly slower at 10 ms. At the 99th percentile the first hardware presentation took 30.64 and 31.11 ms respectively. Showing both readings together saved about one refresh at that percentile.

We then delayed publication of each workload reply, with 40 samples per limit for each added delay. Adding 7 ms produced 40 extra draws at 5 ms and one at 10 ms. Adding 14 ms produced 40 extra draws at both limits. In that case the median time to start painting hardware rose from 5.08 to 10.17 ms. This comparison used a virtual output. Other hardware and refresh rates remain untested.

With the 10 ms default in 0.18.59, a live Release check on the same setup combined all 90 pairs in seconds 2–11. The median time to start painting was 0.80 ms. With 14 ms of added delay, all 40 hardware draws went ahead after a median of 10.09 ms and all 40 late replies drew separately. Injecting pointer motion 1 ms into the wait released all 40 hardware draws after a median of 1.09 ms.
