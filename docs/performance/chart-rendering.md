# Chart rendering baseline

The 0.10.0 Callgrind profile repeats the 0.9.0 six-chart workload at 60 Hz. The comparison also shows where the render thread spends CPU between samples at 119.85 Hz, including frames that cross a readout boundary. [Interactive comparison](callgrind-0.10.0.html)

In the preceding comparison, median process CPU at 60 Hz fell from 11.07% of one core in 0.8.0 to 5.00% in 0.9.0. Separate eight-second traces recorded 481 and 482 submissions. [0.8.0 and 0.9.0 profiles](callgrind-0.9.0.html)

## Workload

On 2026-12-07 the Clang Release build ran in an isolated Plasma/KWin 6.8.4 Wayland session on an i7-5820K and RTX 3080 Ti. The virtual output was 1440 × 900 at 60 Hz and 100% scale. The 1200 × 820 window displayed all six hardware graphs, aggregate CPU, one peak label, a 30-second viewport and 100 ms hardware sampling. The baseline uses 0.8.2 for process timing and 0.8.3 for compositor feedback. Both use the immediate-mode chart renderer.

Start a fresh process for each timing or diagnostic run. Open the window, move the pointer off the plot and let live data accumulate for 32 seconds. Observe five seconds of live following. Scrub across the graph with 90 pointer movements about 31 ms apart, then move off the graph. Focus the timeline with F6, pin with Space, wait for the transition to finish and observe five seconds. Close to the tray and observe another five seconds. Repeat the diagnostic run with `--tray-replay` to exercise repeatable steps, gaps and peak annotations.

For timings, leave `PROCGLASS_TRACE_FRAMES` unset. Use `python3 tools/measureBaseline.py --pid PID --seconds 5` for the stationary modes. CPU percentage is process CPU milliseconds divided by elapsed milliseconds times 100. For the diagnostic run, set `PROCGLASS_TRACE_FRAMES=1` and redirect stderr to a file. Use `python3 tools/summarizeFrameWork.py frames.log --since-us START --until-us END` with monotonic microsecond boundaries for each mode.

## Observations

| Mode | ProcGlass CPU, one core = 100% | Submitted | Confirmed presented | Median presentation interval |
| --- | ---: | ---: | ---: | ---: |
| Live following | 10.77% | 300 | 300 | 16.67 ms |
| Pointer scrubbing | 11.55% | 169 | 169 | 16.67 ms |
| Stationary pin | 2.94% | 50 | 50 | 100 ms |
| Closed to tray | 1.19% | 0 | 0 | — |

Each CPU value is one uninstrumented observation. The submission and presentation columns come from a separate run. KWin discarded zero requests in those intervals. `presents_queued` counts Vulkan requests accepted by the driver. On Wayland, a `presented` or `discarded` record identifies the compositor outcome for the surface commit by its paint-start timestamp. The protocol advertises the clock for presentation times. A missing feedback record is unconfirmed. At most eight requests may await feedback.

In the 0.8.2 live trace, a typical sample-triggered frame made 26 plot scans. The median animation-only frame made zero scans, tessellated 13 series into 33,892 chart vertices, ran one layout and copied 906,768 bytes of whole-window geometry. A pinned sample still scanned 26 times, tessellated 13 series and copied 924,362 bytes. A scan here is a pass to prepare the hardware plot, its peaks or stacks, or to traverse workload plot spans. Point lookups and inspector ranking are outside this counter. Upload bytes cover ImGui vertex and index data.

A separate link of the same Release objects wrapped the executable's imported C++ allocation function (`--wrap=_Znwm`, verified with `nm -u`). The wrapper saw 373 calls across the process lifetime and zero calls inside the four measured live-source intervals. ImGui's allocator separately reported zero allocations during live following and the stationary pin, and eight during pointer scrubbing. This scope excludes allocator calls internal to libraries such as the graphics driver. In deterministic replay, opening the contributor inspector via a pin can perform additional ImGui allocations.

## Reproducing scalar preparation timings

Build the optional Release probe and run it outside a profiler.

```sh
cmake --build --preset linux-clang-release --target procglass_hardware_plot_probe
build/linux-clang-release/procglass_hardware_plot_probe
```

The probe advances a 30-second viewport by 100 ms over 13 deterministic scalar series. It warms a 3,001-record history, measures thread CPU time around plot preparation only and prints the median and range of seven 3,000-advance runs. The 900-pixel and 24-pixel cases exercise individual readings and capture-aligned buckets. Each runs with peak labels off and on. The checksum covers the visible span count, first and last heights, visible maximum and label count. The hardware plot test separately compares every span and peak against a batch reconstruction.

## Staircase corners and fill order

On 2026-12-07 an offscreen EGL/OpenGL fixture rasterized the pinned ImGui triangle output on the RTX 3080 Ti. Six 1.3-unit antialiased staircase series used translucent fills, three missing readings every 67 intervals and an 1800 × 480 RGB comparison area. The reference paints each span's fill, vertical join and horizontal stroke in that order. One variant submitted a joined polyline after all fills in each continuous run. A second variant kept independent two-point strokes but painted them all after the fills. The phase was measured in physical pixels. These comparisons concern the chart primitives before desktop compositing.

| Scale and logical span width | Variant | RGB pixels differing at offsets 0, ¼, ½, ¾ and 1 | Largest channel difference (0–255) |
| --- | --- | --- | ---: |
| 1×, 3 units | Joined polyline | 19,046 · 22,443 · 22,638 · 16,933 · 19,061 | 217 |
| 1×, 3 units | Independent strokes after fills | 3,189 · 1,063 · 0 · 0 · 3,192 | 4 |
| 1.25×, 3.4375 units | Joined polyline | 22,942 · 22,873 · 22,928 · 22,899 · 22,958 | 217 |
| 1.25×, 3.4375 units | Independent strokes after fills | 818 · 826 · 758 · 749 · 818 | 18 |

In the earlier six-row, 300-sample CPU fixture, joining polylines reduced geometry preparation from 0.219 to 0.088 ms per frame and reduced vertices from 35,784 to 21,528. Both paths emitted 75,132 indices. The pixel comparison rules out that substitution for the retained renderer. Batch the original independent stroke footprints and interleave each fill with its join and stroke. Restart the join after a gap. The integrated Vulkan renderer still requires its own fidelity comparison.

Version 0.8.10 reserves geometry for up to 128 spans at once. Each span retains the original paint order, half-unit stroke offset and antialias fringe at both ends. With six rows of 300 intervals, including three missing intervals every 67, median thread CPU time for preparing a frame fell from 263.7 to 145.9 µs in seven alternating runs of 500 frames. Both paths produced the same total vertex and index counts. The fixture used the Clang Release ImGui library and included ImGui frame setup and finalization.

At 1800 × 480 the offscreen GPU fixture found **zero differing RGB pixels** between the batched and original strokes at all five phases, at both 1× and 1.25×. The staircase CTest also compares vertex positions, colors, UVs and resolved triangle indices with the pinned ImGui implementation. It covers fractional and clipped endpoints, gaps spanning two ring segments, zero-height joins, transparent fills, multiple index-buffer segments and the fallback for thin or non-antialiased strokes. Both painters still project and emit each visible span on every frame.

The instrumented virtual 60 Hz native run confirmed all 300 live presentations and zero discards, with a 16.667 ms median interval. The median of its 250 animation-only frames performed zero plot scans, tessellated 13 series into 34,684 chart vertices, ran one layout and copied 925,904 bytes of whole-window geometry. A stationary pin presented 50 times in five seconds, and the closed tray submitted zero frames. The focused staircase test also passed AddressSanitizer and UndefinedBehaviorSanitizer.

## Retained scalar Vulkan geometry

Version 0.8.11 stores one 16-byte record per span. A 4,096-slot ring uses 64 KiB of requested device storage per series, allocated on first use and released with the renderer. The six-row overview with 13 series requests 832 KiB plus one shared 84-byte index pattern. Draws spanning the end of a ring split into two indexed draws. Each draw preserves span order, including translucent fills, and projects the timestamps and heights with the current viewport and axis. The trace reports ImGui geometry and retained history uploads separately.

| Mode, virtual 60 Hz | Batched ImGui CPU | Retained scalar CPU |
| --- | ---: | ---: |
| Live | 8.34% | 5.72% |
| Scrub | 9.77% | 6.76% |
| Stationary pin | 2.98% | 2.59% |
| Closed tray | 1.17% | 1.28% |

Each value is one uninstrumented observation of the original six-row live workload, as a percentage of one CPU core. In the diagnostic run, all 50 pinned sample frames uploaded zero history bytes. The median live animation frame performed one layout and copied 84,044 bytes of ImGui vertices and indices. The scalar draws consumed previously uploaded instances with zero CPU chart tessellations.

An isolated KWin Wayland fixture compared the batched ImGui and retained Vulkan paths on the RTX 3080 Ti. It rendered six rows with gaps, alternate translucent fills, an alpha-blended stroke, clipped leading and trailing readings, and capture times crossing the low 32-bit wrap. Each renderer produced distinct images as the viewport moved. At 1× scale and a three-unit span width, 4,242 · 882 · 15,117 · 356 · 4,221 RGB pixels differed at the five quarter-pixel phases in the 1200 × 640 image. The largest channel difference at each phase was **1/255**. At 1.25× with a 3.4375-unit span width, all five 1500 × 800 images matched exactly. The shader uses an axis-aligned unit normal and the CPU reference uses ImGui’s approximate reciprocal square root. Both preserve the independent stroke ends.

## Preloading both viewport edges

Version 0.8.12 retains CPU capture-time geometry at the displayed level of detail as well as the visible reduction used for axes and edge values. The extra capture cache holds at most 3,001 spans of 24 bytes each per active scalar series (72,024 bytes on x86-64). It has no separate maximum tree or peak index. Closing to the tray releases the hardware plot caches and the Vulkan buffers. A stable pin skips capture maintenance when its visible observations stay the same.

On the six-row virtual 60 Hz trace, 0 of 254 animation-only paints wrote history bytes, compared with 53 of 252 before preloading. The sample-triggered paints supplied a median of 208 bytes for the 13 series. A moving viewport could read up to 14 newly visible scalar values for the CPU view without scanning the plot. All 50 pinned sample frames performed zero plot scans, tessellations and history-buffer uploads. The tray submitted zero frames. Single untraced observations of live, scrub, pin and tray CPU were 5.52%, 5.64%, 2.06% and 1.23% of one core respectively, compared with 5.72%, 6.76%, 2.59% and 1.28% in the preceding version.

A second native fixture substituted partial first and last bucket values, including a draw with four visible spans, a draw crossing the physical ring boundary and an interior join immediately after an adjusted span. Across the two scales and five physical-pixel phases used above, the largest per-channel difference from fresh ImGui rendering was one at 1× and zero at 1.25×. The differential test also checked every span selected from the full capture against a freshly reduced viewport at four detail levels.

## Display-paced motion

KWin’s virtual 1440 × 900 custom mode advertised a refresh interval of 8,343,623 ns. In 0.8.13 a Wayland frame callback wakes the main loop when the compositor is ready for another commit. At most one callback is outstanding. Input and samples that arrive while it is outstanding accumulate for the next layout. The X11 backend uses an absolute deadline derived from the display mode. CPU timing and presentation feedback come from separate runs.

| Five seconds live, virtual 119.85 Hz | Timer in 0.8.12 | Display pacing in 0.8.13 |
| --- | ---: | ---: |
| Distinct positions presented | 312 | 600 |
| Median positions per complete 100 ms sample | 6 | 12 |
| One / two / three refreshes between presentations | 77 / 183 / 51 | 599 / 0 / 0 |
| ProcGlass live CPU, one core = 100% | 6.44% | 9.06% |
| ProcGlass CPU during scrubbing | 10.54% | 8.72% |
| ProcGlass CPU at a stationary pin | 2.49% | 2.50% |
| ProcGlass CPU closed to the tray | 1.39% | 1.19% |

A repeat using the final build confirmed 600 distinct presented viewports with zero discards. All 550 animation-only frames performed zero plot scans, chart tessellations and history-buffer uploads. The 50 frames that coalesced a sample with animation uploaded a median 208 bytes. Every frame still ran one layout and copied a median 84,872 bytes of ImGui geometry.

In a second live session the compositor changed from 60 to 120 Hz while ProcGlass was open. The client submitted 132 and 263 distinct viewport positions in the corresponding 2.2-second windows. Reversing Ctrl+wheel during an eased zoom changed its destination. Minimizing submitted zero frames during 20 hardware samples and restoration preserved the pin. With animations disabled the live view submitted once per sample. In a separate fixture the collector thread paused for two seconds while the desktop thread kept running. The chart reached the last measured endpoint and submitted zero frames during the final 1.7 seconds of the pause. It resumed on the next sample. The Xwayland run verified the refresh-rate deadline and minimize/restore separately using submission timestamps.

KWin 6.8.4 behaved differently when another opaque fullscreen surface covered the entire mapped application. A capture confirmed the foreground color over ProcGlass. In two seconds the client still submitted 120 frames at 60 Hz, retained visible status and received positive presentation feedback. Frame callbacks alone cannot identify that case on this backend. The physical display and combined application/compositor cost remain separate qualification steps.

## Reusing the overview layout

Version 0.8.14 separates the scalar overview into window controls and labels, numeric fields with fixed anchors, and moving plots. A display tick can present a different viewport using the previous ImGui layout. The renderer reuses numeric glyph geometry until a reading or axis changes. A sample crossing, including the first display tick that reveals a newly captured interval, can change the numbers without laying out the window. Pointer input, settings, active interactions, and changes of window size still run the full layout.

A five-second live run at 1200 × 820 on a virtual KWin 119.85 Hz output presented 600 distinct positions. All 599 presentation intervals were 8.344 ms, with a median of 12 positions per 100 ms sample. All 550 animation-only frames performed zero ImGui layouts, history scans, chart tessellations, history-buffer uploads and ImGui allocations. Their median paint time was 382 µs. The preceding 0.8.13 run took 457 µs with one layout per animation frame. The Vulkan UI backend still copied a median 83,952 bytes of UI geometry per animation frame, including unchanged text and chrome.

| Whole-process CPU, one core = 100% | 0.8.13 | 0.8.14 |
| --- | ---: | ---: |
| Following live | 9.06% | 9.01% |
| Scrubbing | 8.72% | 11.83% |
| Stationary pin | 2.50% | 2.69% |
| Closed to tray | 1.19% | 1.45% |

Each CPU column is a separate uninstrumented run against live samples. The measurements show little change in live whole-process CPU. Scrubbing still uses the interactive layout. The traced pin held one viewport position while presenting on sample updates, and the closed tray submitted no frames.

A deterministic Vulkan fixture compared a fresh full layout with a retained viewport at 16, 33, 50 and 66 ms past the last capture boundary. It exercised gaps, utilization, rates, readouts, and zero through three peak labels. All eight captured RGB images matched exactly, including the wide 1200 × 820 layout at 1× and the compact 740 × 820 layout at 1.25×. The Vulkan validation layer reported no errors. Physical-display latency and total compositor cost remain unmeasured for this version.

## Resident window and readout buffers

Version 0.8.15 keeps 256 KiB of device-local storage for ordinary window geometry and 128 KiB for numeric fields. The renderer allocates this buffer on first use and releases it on close to tray. Host mirrors grow with actual content up to the same bounds. A new layout or readout revision compares its vertex and index bytes with the resident copy. A changed range is transferred once on the graphics queue, with barriers covering earlier draws and later reads. The plot layer continues through the ImGui Vulkan upload path. Layouts exceeding the bounds and windows with custom draw callbacks use the stock backend in their original painting order.

On the six-row virtual 119.85 Hz workload the GPU received **zero window bytes** throughout the five-second live measurement. All 549 animation-only frames recorded zero layouts, history scans, chart tessellations and history uploads. The median UI transfer fell from 83,952 to 25,216 bytes. Changed numeric fields accounted for 661,892 bytes over the full five seconds. Total UI transfers fell from 50,438,728 to 15,667,192 bytes. KWin confirmed 599 presentations with 598 distinct positions and a median interval of 8.344 ms.

Two untraced observations per binary ran in the order previous, current, current, previous. The percentages below use one CPU core as 100%. The reduction in transfer volume did not establish a corresponding reduction in whole-process CPU.

| State | 0.8.14 runs | 0.8.15 runs |
| --- | --- | --- |
| Following live | 8.37%, 8.94% | 8.71%, 8.44% |
| Scrubbing | 10.99%, 11.91% | 12.30%, 11.63% |
| Stationary pin | 2.46%, 2.63% | 2.55%, 2.05% |
| Closed to tray | 1.26%, 1.33% | 1.27%, 1.17% |

The wide and compact overview fixtures matched fresh renders in all eight RGB comparisons. A second set of eight comparisons added a window above the plot. It exercised the retained draw order, fallback for a custom callback, and fallback for 5,200 added rectangles that exceeded the window budget. All images matched and Vulkan validation reported no errors.

## Mapped plot uploads

Version 0.8.16 copies moving ImGui plot geometry to coherent host-visible memory owned by the acquired swapchain image. The renderer waits for that image's fence before writing. Each allocation grows to the next power of two, typically 32 KiB in the six-row fixture, with a 512 KiB ceiling per image. Larger plots and devices without a compatible memory type use the ImGui backend. Replacing the swapchain releases the mappings. Window geometry and numeric fields keep their independent device-local regions.

The virtual 119.85 Hz Release run presented 600 distinct positions in five seconds. All 599 intervals measured 8.344 ms, with a median of 12 positions per sample. All 550 animation-only frames recorded zero layouts, plot scans, chart tessellations and history uploads. The warmed window added zero plot-buffer mappings and copied a median of 25,032 UI bytes per animation frame. A stationary pin still submitted 50 identical viewport positions in five seconds. Closing to tray submitted zero frames.

| Whole-process CPU, one core = 100% | 0.8.15 runs | 0.8.16 runs |
| --- | --- | --- |
| Following live | 9.26%, 8.66% | 8.95%, 8.60% |
| Scrubbing | 11.69%, 11.52% | 12.87%, 11.92% |
| Stationary pin | 2.68%, 2.61% | 2.51%, 2.51% |
| Closed to tray | 1.30%, 1.26% | 1.34%, 1.24% |

The uninstrumented runs alternated binaries in previous, current, current, previous order against live capture. They establish the steady mapping count and give overlapping live CPU readings. Eight full-window RGB comparisons against fresh draws matched at four fractional positions at 1× and 1.25×, including an overlapping window, a callback and an oversized draw list. Synchronization validation reported no errors.

## Physical 120 Hz display

On 2026-12-07, version 0.8.16 ran on the physical KWin Wayland desktop with an RTX 3080 Ti and NVIDIA driver 620.85.02. HDMI-A-1 remained at 3840 × 2160, 119.88 Hz, 2× scale with HDR enabled. Fresh processes used temporary preferences. The six-row aggregate overview warmed for 31 seconds in the tray before opening at 1200 × 820 logical pixels. Its plots covered 30 seconds, hardware sampling ran every 100 ms and each row could label one peak. The separate Wayland fixture scrolled a 900 × 480 logical chart with four precomputed pixel phases. Its one 13.2 MiB image contained the entire test history. KWin scaled its 1× source on the 2× output. The fixture omitted acquisition, changing samples, numeric fields and interaction overlays.

| State | Client CPU | KWin CPU | Combined CPU | Client / KWin RSS, MiB | Client / KWin voluntary switches per second |
| --- | ---: | ---: | ---: | ---: | ---: |
| Desktop before / after | — | 8.25% / 9.22% | 8.25% / 9.22% | — / 988 | — / 518–539 |
| Closed tray before first open | 1.10% | 8.71% | 9.81% | 44.6 / 988.3 | 60 / 615 |
| Full live overview | 9.05% | 13.15% | 22.20% | 202.4 / 988.6 | 926 / 1,084 |
| Minimized after open | 1.26% | 11.29% | 12.55% | 202.4 / 988.7 | 75 / 563 |
| Prepared chart, batches of four | 0.20% | 12.32% | 12.51% | 2.5 / 1,001.5 | 30 / 727 |

These are raw process CPU totals, where 100% is one logical core. KWin also served the rest of the desktop. Each observation lasted six seconds for the overview, four for the prepared chart and desktop, and three for the tray and minimized window. Voluntary context switches provide a wakeup proxy. KWin imported the fixture's shared buffer after the client unmapped it, so client RSS alone understates its memory cost. NVIDIA process monitoring reported 40 MB of framebuffer memory for the open application and 277 MB for KWin, rising to 291 MB for KWin during the prepared-chart run. Available utilization samples were intermittent. Per-frame GPU execution time was unavailable from these counters.

The Release binary initially ran with the user's implicit LunarG validation override enabled. That live overview used 23.11% client CPU and 16.46% KWin CPU. The table uses a fresh process with `DISABLE_VK_LAYER_LUNARG_override=1` and `VK_LOADER_LAYERS_DISABLE=VK_LAYER_KHRONOS_validation`. The desktop configuration was unchanged. Per-commit presentation feedback also has a measurable cost. The traced overview used 11.12% client CPU. The prepared chart with four crops per callback used 0.71% client CPU with feedback enabled, compared with 0.20% without.

KWin reported a refresh interval of 8.342 ms. In a separate six-second traced overview run it confirmed 719 distinct positions and discarded two submissions. Median presentation spacing was 8.342 ms, and two gaps exceeded 13 ms. All 661 animation-only paints recorded zero layouts, plot scans, chart tessellations and history uploads. The minimized window submitted zero frames while capture continued. With feedback enabled, the four-crop fixture presented 715 of 720 positions, and the twelve-crop fixture presented 718 of 720.

### Interaction latency

A pipe delivered timestamped test input directly to a temporary ProcGlass build on the physical display. Its GLib event loop dispatched ordinary SDL key and pointer events through the production handlers. For each keypress the probe matched the changed selection or zoom duration to the first successful Wayland presentation carrying that state. Both timestamps used `CLOCK_MONOTONIC`. The median time from writing to the pipe to the application's input handler was 0.09 ms over 85 events. These timings start in software and end at compositor-reported presentation. Keyboard hardware and panel response lie outside the measurement.

The compositor fixture read the same type of input at its next batch, shifted the crop by 30 source pixels and marked each commit with the input sequence. Feedback identified the first displayed crop with that sequence even when an earlier commit was discarded. Each batch size ran twice in forward and reverse order with 24 inputs per run.

| Visible response | Observations | Median | 95th percentile | Maximum |
| --- | ---: | ---: | ---: | ---: |
| ProcGlass moves the pin by one second | 18 | 18.84 ms | 21.91 ms | 21.91 ms |
| ProcGlass begins an eased zoom | 12 | 36.72 ms | 40.49 ms | 40.49 ms |
| Prepared chart changes crop, one at a time | 48 | 27.84 ms | 32.37 ms | 35.40 ms |
| Prepared chart changes crop, batches of four | 48 | 42.94 ms | 56.89 ms | 57.53 ms |
| Prepared chart changes crop, batches of twelve | 48 | 68.84 ms | 117.53 ms | 124.26 ms |

With the pointer stationary over a live chart, ProcGlass presented 359 positions in three seconds and KWin discarded one submission. All 330 animation-only paints ran a full layout. Pinning the chart at one position presented 30 frames in three seconds. These are targets for the interactive and stationary paths.

Keep the portable Vulkan renderer as the default. The twelve-crop FIFO batch introduces up to 124 ms of measured input delay even with its pixels already prepared. The four-crop prototype illustrates a lower client CPU budget for steady motion. Adoption still requires a matched footprint, equivalent live sample and overlay updates, and pixel comparisons at arbitrary zoom and fractional scale on the physical output.

## Stationary pins

Version 0.8.17 keeps the last presented pin on screen between visible changes. On a data notification the desktop checks the viewport, inspector range, selected device streams, per-core samples and device labels before entering ImGui or acquiring a swapchain image. The inspector can include the preceding comparison interval or the entire workload scan covering a selected point. A workload scan can change the contributor catalog, so a new scan still refreshes a pin showing workload information. Input, presentation retries, unfinished layout, settings and animation continue through the ordinary paint path.

The pin remembers the identity, first and last serials, and clipped leading timestamp of each relevant interval slice. Storage has one slot per configured graph, up to 32, plus the hardware and stack slots and a copy of the device names. A frozen range can still lose a peak when a later sample exceeds a plateau that began inside the pin. The peak indexes recheck unresolved neighbours and compare the ranked labels. A settled summit requires no further sample reads until retention can affect its predecessor.

| Three seconds pinned, physical 119.88 Hz with tracing | 0.8.16 | 0.8.17 |
| --- | ---: | ---: |
| Hardware sample notifications | 30 | 30 |
| Window presentations | 30 | 0 |
| ProcGlass CPU, one core = 100% | 2.81% | 1.48% |
| ProcGlass voluntary context switches per second | 302 | 64 |
| KWin CPU | 11.39% | 11.33% |

The repeat used the same six-row overview and window-local input probe as the physical latency test. Its 30 pin checks took a median of 22 µs and read one new value across the peak indexes. All eight subsequent keyboard pin movements reached presentation, with a median of 17.06 ms from software input. Live following presented 241 distinct positions in two seconds. All 221 animation-only paints recorded zero layouts, plot scans, chart tessellations and history uploads.

On the isolated virtual 119.85 Hz workload, one untraced observation per binary measured 2.39% and 1.13% ProcGlass CPU at the stationary pin. Voluntary switches fell from 273 to 65 per second. Closed-tray CPU measured 1.30% and 1.36%. In the separate traced run, 51 pinned notifications produced zero submissions or layouts and read one peak value. The baseline trace had 50 layouts, 50 submissions and 600 peak readings. Native workload replay also exercised a stationary hover, minimize, restore and return to live. The minimized window submitted zero frames during 20 hardware samples and restoration preserved the selection.

## Stationary hover on live hardware charts

Version 0.8.18 retains the position of a stationary pointer within a hardware chart. Each refresh maps that position into the displayed capture interval. The crosshair and peak labels use the resulting timestamp, the numeric fields use the observation covering it, and the footer reports gaps. A contributor tooltip keeps its layout while the covering workload scan, chart measurement availability and catalog publication that supplied its text stay the same. A change to those inputs or to the footer line wrap requests layout.

| Three seconds hovering over a live scalar chart, physical 119.88 Hz | 0.8.17 | 0.8.18 |
| --- | ---: | ---: |
| Animation-only frames with a full layout | 331 of 331 | 0 of 327 |
| Sample-triggered layouts | 30 | 30 |
| Median UI geometry uploaded per animation frame | 95,980 bytes | 26,596 bytes |
| Distinct positions presented / submissions discarded | 357 / 4 | 353 / 4 |
| Median presentation interval | 8.342 ms | 8.343 ms |
| ProcGlass CPU, one core = 100% | 14.18% | 9.87% |
| KWin CPU, same scale, whole desktop | 15.98% | 13.96% |

These traced Release runs used the physical window-local input probe, six default rows and 100 ms sampling. Every animation-only frame in both runs recorded zero plot scans, chart tessellations and history uploads. The new build displayed 241 distinct positions without a discard in a separate two-second unhovered interval. The stationary pin and minimized window submitted zero frames. An earlier 0.8.18 probe run during development measured 11.45% client CPU during hover and nine discards, so the physical tests still show occasional missed refreshes.

On an isolated virtual 119.85 Hz output, one untraced five-second hover measured 11.65% ProcGlass CPU before and 8.39% after. The 90-move scrub measured 9.95% and 10.44%. In a separate traced scrub, 83 pointer updates coincided with animation and seven with a hardware sample. All 90 ran a layout, all reused the scalar plot geometry, and only the seven sample updates transferred history bytes.

The Vulkan comparison used a stationary pointer in the CPU plot at four between-sample offsets, with peak and contributor limits from zero to three. It compared each full window against a fresh immediate-mode layout at the same timestamp, at 1200 × 820 logical pixels and 1× scale, then at 740 × 820 and 1.25× scale. All eight RGB image pairs matched exactly. The headless `app.timeline-interaction` regression also crosses a workload scan boundary, enters and leaves a hardware gap, publishes a new scan and disables contributor tooltips. It compares the numeric and plot vertices with a fresh layout after a reading changes beneath the pointer.

## Stacked CPU navigation

At a fixed chart resolution, version 0.8.19 maintains groups over the entire retained CPU capture. Each observation's serial identifies its group. A range-maximum tree chooses the busiest observation at a clipped boundary, including the earliest sample on a tie. Every displayed core value comes from that one observation. Moving either viewport edge within the same pair of samples reuses the previous selection. If every incoming observation is longer than the requested bucket, the original sample groups also survive a zoom change. During an eased zoom that changes the grouping, the renderer prepares the visible observations at each intermediate resolution and preloads the rest when the zoom settles.

The optional Release probe starts each trial with 3,001 observations, 32 logical CPUs, 100 ms sampling and a 30-second viewport. Run the following in the project root.

```sh
cmake --build --preset linux-clang-release --target procglass_hardware_plot_probe
build/linux-clang-release/procglass_hardware_plot_probe --stack
```

The table gives median thread CPU nanoseconds per preparation over seven trials of 6,000 calls on the i7-5820K, pinned to one logical CPU. Follow advances the viewport twelve times per sample. Seek moves the viewport back through 210 seconds of history and wraps to the newest data. Append adds a sample on every call. Zoom varies the viewport duration from 30 to 48.66 seconds. The 24-pixel case deliberately groups many observations into each column. The baseline uses the same driver against the 0.8.18 implementation.

| Operation | 900 pixels, before → after | 24 pixels, before → after |
| --- | ---: | ---: |
| Follow | 607 → 482 ns | 482 → 487 ns |
| Seek | 1,618 → 555 ns | 4,108 → 623 ns |
| Append | 495 → 566 ns | 542 → 631 ns |
| Zoom | 1,907 → 514 ns | 5,424 → 2,431 ns |

All eight representative checksums agreed. Across 42,000 calls per cell, the new seek, follow and append cases performed zero group scans after warm-up. Previously both seek cases performed 41,993 scans. At 24 pixels, following also scanned 1,085 times and appending scanned 13,300 times. Zoom at 900 pixels dropped from 41,993 scans to zero. At 24 pixels the successive zoom steps still required 41,993 visible regroupings.

The stack plot allocates on first use and releases its arrays when the window closes to the tray. At capacity, 3,001 group slots occupy 144,048 bytes on x86-64. The new arrays use an additional 57,344 bytes for 4,096 double-precision load fractions, 8,192 16-bit tree entries and 4,096 16-bit group positions. Appending updates the new leaf and its affected ancestors. Expiration drops groups from the front and can reselect the leading representative. An allocation-counting Release fixture observed four initial allocations totaling 201,392 bytes and zero further allocations over 1,000 appends with 4,000 seeks and 1,000 zoom changes. The recorder and tray do no index maintenance.

The headless `app.hardware-plot` test compares each displayed group against independent batch grouping during forward and backward navigation. It covers gaps, partial buckets at both edges, ties across a ring wrap, offline cores, clipped retention, a reader missing the entire ring, source replacement and changes of zoom. On an isolated KWin output with native Vulkan, five fractional-pixel phases at each of 1× and 1.25× scale matched the previous painter pixel for pixel. The fixture varies the number of logical CPUs and includes capture gaps, low-word timestamp wrap, translucent stacks and five levels of column detail.

In one pair of uninstrumented four-core replay runs on virtual KWin at 119.85 Hz, the six-row stacked overview used 10.40% of one core before and 11.52% after. The closed tray used 0.69% and 0.61%, with 50 voluntary context switches per second in both runs. These are five-second observations. The stack painter still walks the visible core values and emits ImGui rectangles and upper strokes on every refresh.

A separate traced five-second run presented 600 distinct live positions, twelve per sample at the median. All 550 animation-only paints recorded zero plot scans and zero history-buffer bytes. Each still ran one layout and tessellated the stack, emitting a median 4,000 chart vertices. Median total UI geometry was 182,222 bytes per animation frame. A native replay also verified the per-core and contributor tooltips and renderer recreation after closing to the tray.

## Retained stacked CPU rendering

Version 0.8.20 draws all visible CPU groups in one Vulkan draw. Each group refers to the same simultaneous per-core observation as the immediate painter. On sample arrival, the desktop encodes its rounded cumulative core boundaries as a column of two-bit palette indices. The shader draws the colored area and then its antialiased upper stroke. Opacity, theme colors, time bounds and the representatives of clipped edge groups are draw parameters. A change of plot height or framebuffer density repacks the columns. Changing the zoom can regroup the capture while reusing the packed observations.

The GPU buffer holds 4,096 twelve-byte group slots and 4,096 columns. Each column has an eight-byte header and one 32-bit word per 16 physical rows. Allocation rounds the column capacity up to the next power of two in words. For a 120-physical-pixel stack this requires 304 KiB on the device, plus a reusable 64 KiB CPU staging area. A larger allocation waits for in-flight draws before replacing the descriptor. Transfer and shader barriers protect updates at the current capacity. The desktop creates these resources on first use and releases them on close to tray. Unsupported line styles, an unavailable Vulkan allocation or a plot taller than 16,384 physical pixels use the ImGui painter.

### Five seconds of live four-core replay on virtual KWin

| Six-row overview, 100 ms samples, 119.85 Hz | 0.8.19 | 0.8.20 |
| --- | ---: | ---: |
| Animation-only frames | 550 | 550 |
| Full layouts / chart tessellations on those frames | 550 / 550 | 0 / 0 |
| History scans / history bytes between samples | 0 / 0 | 0 / 0 |
| Median chart vertices built per animation frame | 4,000 | 0 |
| Median UI bytes uploaded per animation frame | 182,222 | 24,848 |
| Median history bytes on paints triggered by a sample and animation | 192 | 232 |

Two traced runs during qualification each presented 600 frames, with 600 and 599 distinct viewport positions respectively. Both recorded a median 12 positions per sample and an 8.344 ms presentation interval. The test warmed 30 seconds of history, followed live, scrubbed with 90 pointer moves, pinned the timeline and closed to the tray. The closed tray submitted zero frames.

In separate untraced runs, whole-process live CPU fell from 11.52% of one core in 0.8.19 to 7.69% in the final build. Scrubbing went from 11.75% to 9.62%, the stationary pin from 0.74% to 0.79%, and the closed tray from 0.61% to 0.69%. The closed tray averaged 50 voluntary context switches per second in both versions. These are single runs of each binary. An earlier build of the retained stack measured 7.03% live CPU on the same replay.

### Pixels and inspection

The GPU fixture compared the immediate and retained painters at five physical-pixel offsets from zero through one, five grouping resolutions and two display scales. Its 19 ms samples cross capture gaps and the low 32-bit timestamp boundary. The fixture varies the number of online CPUs, chart height, viewport, opacity and the representative at either edge. Each comparison also rendered twice more with the same inputs and checked for zero tessellations and history uploads.

At 1× the largest difference across the 25 images was one RGB level per channel. At 1.25×, at most three pixels per image differed by two levels, and every other pixel was within one level. The shader approximates the filtered fringe of ImGui's one-pixel upper stroke. Vulkan validation reported no errors. Native window replay checked the per-core and contributor tooltips and renderer recreation after closing to the tray. Both Clang presets passed all 25 tests. The plot regression also passed AddressSanitizer and UndefinedBehaviorSanitizer.

On the physical 3840 × 2160, 119.88 Hz KWin output with 2× scale, the test activated the stack through Settings, focused the timeline with F6 and moved the pointer using the window-local input probe. Testing exposed a second source of layouts. ImGui treats the keyboard-focused item as hovered during navigation. The plot now queries pointer hover explicitly while continuing to draw the keyboard focus and hints.

| Physical display, traced Release | ProcGlass CPU | Whole-desktop KWin CPU | Presentations / discards | Layouts on animation-only frames |
| --- | ---: | ---: | ---: | ---: |
| Live stack, five seconds | 11.42% | 17.01% | 590 / 9 | 0 of 549 |
| Stationary pointer over the CPU chart, three seconds | 12.07% | 17.20% | 353 / 5 | 36 of 328 |
| Stationary pin, three seconds | 1.54% | 11.35% | 0 / 0 | 0 frames |
| Minimized, two seconds | 1.34% | 11.94% | 0 / 0 | 0 frames |

Live following presented 590 distinct positions at a median spacing of 8.343 ms. Hover presented 352 distinct positions at a median spacing of 8.342 ms. An earlier physical run during the isolated image comparisons recorded 589 distinct live positions and seven discards, with ProcGlass at 10.28% and KWin at 13.93%. All animation-only paints recorded zero plot scans, tessellations and history bytes. A stationary pointer can reuse its core tooltip until the selected simultaneous observation changes. In a gap the tooltip includes the moving capture time. Refreshing either kind of tooltip still takes a layout. Occlusion, workload geometry and the matched compositor comparison remain separate qualification work.

## Retained workload charts

Version 0.8.21 keeps one instance per four-second scan in a device-local vertex buffer. A 28-byte instance contains the two capture times, four values and independent availability and partial-coverage flags for CPU, reads, writes and RSS. The original observation counts still supply the tooltip. The ring uses 128 slots (3,584 bytes) for at most 76 retained observations. The renderer allocates it when a visible workload series first needs it. Four series share the buffer and the existing index pattern for a fill and two strokes. The viewport, scaling, colors and clipped start of the oldest observation are draw parameters.

At steady state each newly retained scan adds 28 bytes. A lane or member change creates a new history identity. The next draw preloads that capture. If the renderer skips several publications, it catches up from at most two runs across the device-ring wrap. A closed tray releases the buffer. ImGui retains the fallback for an unavailable pipeline, incompatible line style or a capture exceeding the buffer capacity.

### Workload scrub on virtual KWin

The 119.85 Hz replay opened a build job from a pinned CPU selection. Its storage and RSS charts shared the CPU timeline. A probe moved the pointer 120 times inside the selected job and then left it stationary. The traced runs included the per-core hardware stack and verified the job's contributor tooltip and tray reopen. The following counts are for the approximately 2.2-second scrub.

| Traced six-row overview with workload details | 0.8.20 | 0.8.21 |
| --- | ---: | ---: |
| Submitted frames | 141 | 141 |
| Plot scans / chart tessellations | 564 / 564 | 0 / 0 |
| CPU-generated chart vertices | 25,944 | 0 |
| Full layouts | 141 | 141 |
| Median paint time on pointer-only frames | 708 µs | 730 µs |

Every pointer-only frame in both runs transferred zero history bytes. During the following two-second pin, one new workload scan in the retained run added 28 bytes beyond the coincident hardware publication. The open contributor inspector still ran layout on the hardware sampling wakes.

Two pairs of separate untraced runs used the scalar hardware overview with the same job open. The first pair ran the old binary first, the second pair the new binary first. Scrub CPU was 8.17% then 7.42% of one core in the first pair and 9.29% then 6.94% in the second. Whole-process CPU therefore showed no consistent improvement across both pairs. Closed-tray CPU in the second pair was 0.68% in 0.8.21 and 0.65% in 0.8.20. Both closed trays averaged 50 voluntary context switches per second over five seconds.

### Fractional motion, coverage and graph reconfiguration

The native Vulkan fixture compared immediate and retained workload series at five quarter-pixel offsets and display scales of 1× and 1.25×. Four selections exercised a noninteger zoom, retention clipping and gaps, an empty viewport and a replacement workload source. The metric patterns included partial coverage, missing values, measured zero, translucent fills and overlapping read and write strokes. The time bounds crossed the low 32-bit timestamp boundary. The 40 image pairs differed by at most one RGB level per channel. The empty selections matched exactly. Repeated draws transferred zero history bytes and produced zero CPU chart vertices.

The first version of the shader shifted one vertical boundary by a physical pixel in the 1.25× test. At one timestamp, the device's division approximation put the boundary on the other side of a rasterization tie. Correcting the quotient using the multiplication residual restored the original coverage. Vulkan validation reported no errors. Both Clang presets passed all 25 tests. The workload plot test also ran with AddressSanitizer and UndefinedBehaviorSanitizer.

A second native fixture reordered hardware graphs, switched between two GPUs and two I/O devices, resized the window and toggled stacked CPU. With the font atlas warmed through the same configuration changes, all four windows matched pixel for pixel with and without rebuilding the hardware plot caches. Separate cold-start comparisons with different atlas warm-up sequences differed at 3–43 pixels per window, concentrated on glyphs.

A frozen scalar capture still exposes a preparation cost during reverse panning. A 900-pixel CPU chart over a 30-second window moved backward 600 times by 8 ms through an unchanged 3,000-sample history. It rebuilt the visible spans on 72 moves and read 21,648 scalar values. Returning forward through the same range performed zero scans and read 48 newly visible values. This leaves an R-040 requirement for bidirectional selection of prepared scalar geometry and its axis.

## Bidirectional scalar navigation

Version 0.8.22 keeps one set of merged, capture-aligned spans per drawn scalar series. A viewport borrows the interior of that ring. At either edge a partially visible bucket can change its maximum and split from or join its neighbor. A range-maximum tree over the original observations supplies the exact edge values and axis. Seeking within the resident capture can reuse it even after newer samples arrive. Seeking into newer data, changing devices or changing bucket width refreshes the affected geometry.

For a 3,001-observation ring the index uses 4,096 leaves and 4,096 internal slots, totaling 64 KiB per prepared metric. Thirteen such indices use 832 KiB. This replaces a second set of visible spans and its rolling-maximum deque. The first draw allocates the index. Subsequent samples update a leaf and its ancestors until their maximum stays the same. A tray-only session maintains no viewport index.

### Pan and seek costs

The Release preparation benchmark used 13 scalar series, 100 ms observations with gaps, a 30-second viewport and peak labels enabled. Each value below is the median of five trials of 3,600 operations on one pinned CPU, in microseconds per operation. The 61-pixel case groups multiple observations per bucket. The checksums include the visible spans, axis and peak count and matched the earlier version in all ten scenarios.

| Operation | 900 px, 0.8.21 | 900 px, 0.8.22 | 61 px, 0.8.21 | 61 px, 0.8.22 |
| --- | ---: | ---: | ---: | ---: |
| Pan backward by 8 ms | 12.91 | 1.97 | 9.71 | 1.58 |
| Seek across the capture | 88.02 | 14.24 | 86.64 | 11.88 |
| Pan forward by 8 ms | 1.36 | 1.56 | 1.47 | 1.61 |
| Follow with twelve moves per sample | 2.02 | 2.56 | 2.26 | 2.65 |
| Append and prepare on every operation | 10.08 | 11.32 | 11.64 | 12.19 |

The frozen 600-step CPU regression recorded zero scans and zero scalar reads in both directions. The new index adds some preparation cost during live following. Its largest gain was on disjoint seeks, where the previous reducer repeatedly traversed the entire viewport.

### Middle-button drag and pixel comparison

A 1200 × 820 six-row replay followed live for 40 seconds on a virtual 119.85 Hz KWin output. The probe held the middle button, moved horizontally in 2-pixel steps, reversed, then released. The measured drag covered about nine seconds of capture time in each direction while new samples continued arriving. Each run recorded 228 pointer-only paints after the first 120 ms of the drag.

| Work across pointer-only paints | 0.8.21 | 0.8.22 |
| --- | ---: | ---: |
| History scans | 1,204 | 0 |
| Scalar observations read by chart preparation | 364,038 | 0 |
| History bytes uploaded | 6,656 | 0 |
| Chart tessellations | 0 | 0 |
| ImGui layouts | 228 | 228 |
| Median paint duration | 659 µs | 643 µs |

A separate Vulkan test rendered the same six scalar series from a fresh visible reduction and the indexed capture. All 40 image pairs matched exactly across five quarter-pixel offsets, four viewport and detail combinations and display scales of 1× and 1.25×. Inputs included empty viewports, repeated equal bucket maxima, missing values, long observations and capture times across the low 32-bit wrap. Repeated retained draws uploaded zero history bytes. Vulkan validation reported no errors. Both Clang presets passed all 25 tests. The plot regression also passed AddressSanitizer and UndefinedBehaviorSanitizer.

Two pairs of uninstrumented runs measured whole-process CPU as a percentage of one core. The first pair ran 0.8.22 first and the second ran 0.8.21 first. Each run warmed the replay for 31 seconds before the five-second live measurement.

| Replay state | First pair, 0.8.21 → 0.8.22 | Second pair, 0.8.21 → 0.8.22 |
| --- | ---: | ---: |
| Following live | 5.79% → 7.94% | 7.42% → 8.34% |
| Middle-button drag | 6.72% → 7.94% | 8.82% → 7.88% |
| Stationary pin | 0.75% → 0.75% | 0.75% → 0.70% |
| Closed tray | 0.68% → 0.74% | 0.69% → 0.72% |

Live CPU was higher in both pairs, and the direction of the whole-process drag result varied. In the first pair the earlier binary averaged 1,048 voluntary context switches per second during live following. The other three live runs measured 917–918 per second. Closed-tray runs averaged 50–50.2 per second. Live RSS increased by 540 and 660 KiB in the two pairs. The repeatable gains here are the elimination of history work during prepared navigation and the lower CPU time in the isolated reverse-pan and seek benchmarks.

## Pointer motion and middle-button pan

Version 0.8.23 coalesces queued mouse positions inside a settled plot. A middle-button grab uses the original time and horizontal scale throughout the drag. Moving the pointer updates the inspected time, selected readings, peaks and crosshair. The cached tooltip reuses its glyphs. A Vulkan translation and updated clip rectangles move it to the position ImGui chooses for the new pointer location, including placement on the other side of the cursor near the viewport edge.

Buttons, wheel events and keyboard input still go through ImGui in order. A toolbar change on leaving live following, a different contributor scan or core observation, crossing the plot boundary, and clipped tooltip content each request a fresh layout. A release or loss of focus ends the grab through the normal input path.

### Virtual KWin drag

The Release replay used a 1200 × 820 six-row window, 100 ms samples and a virtual 119.85 Hz output. After 40 seconds of live history the test pressed the middle button, moved 120 times in each direction and released it. The chart moved across approximately nine seconds of history each way. The pointer-only counts below exclude the first 120 ms of the drag.

| Work on pointer-only frames | 0.8.22 | 0.8.23 |
| --- | ---: | ---: |
| Frames / full layouts | 222 / 222 | 226 / 0 |
| History scans / chart tessellations / history bytes | 0 / 0 / 0 | 0 / 0 / 0 |
| Median paint duration | 613 µs | 444 µs |

For each version, 232 middle-button moves could be matched individually to presentation feedback by the displayed time origin. Median UI geometry transferred on these frames fell from 104,414 to 26,596 bytes. The median time from issuing a move through the private compositor to presentation was 11.52 ms before and 11.18 ms after. The 95th percentiles were 16.91 and 15.57 ms. These timings include virtual input delivery and compositor scheduling. In the retained run all 11 moves coalesced with an animation wake also skipped layout. The 41 hardware-only wakes during the held grab still ran a layout.

In two separate untraced runs, whole-process drag CPU went from 7.15% to 6.37% of one core. Live following measured 7.18% and 7.56%, the stationary pin 0.69% and 0.70%, and the closed tray 0.64% and 0.65%. Closed-tray voluntary context switches averaged 50 per second in both versions.

The interaction regression compares the plotted geometry, readouts, tooltip placement and time origin with a fresh layout. It covers plain hover, leaving live following, reversing a grab, release and a pointer outside the plot. A native Vulkan fixture also compared the complete window after several successive translations, including repeated positions, contributor counts from zero through three and two display scales. All eight comparisons matched pixel for pixel. The same eight pairs matched when a large background draw list forced the stock ImGui Vulkan upload path. The resident renderer uploaded zero window or history bytes on repeated moves. Vulkan validation reported no errors, and both Clang presets passed all 25 tests.

### Physical display

A traced Release replay ran on the 3840 × 2160, 119.88 Hz KWin output at 2× scale. A pipe injected SDL events into the test window and left the desktop pointer in place. During three seconds of live following, 361 distinct positions presented at a median interval of 8.341 ms. During the 3.65-second drag measurement, all 202 pointer-only paints that moved the timeline skipped layout and plot scans. Hardware changes still accounted for layouts. The stationary pin and minimized window each presented zero frames in two seconds.

| Replay state | ProcGlass CPU | Whole-desktop KWin CPU | Combined |
| --- | ---: | ---: | ---: |
| Following live | 10.53% | 15.53% | 26.06% |
| Middle-button drag | 7.71% | 14.22% | 21.93% |
| Stationary pin | 0.80% | 9.86% | 10.66% |
| Minimized | 0.71% | 10.96% | 11.67% |

Of 220 issued moves, 219 could be matched individually to a presented position within 3 ms of its expected captured time. From writing the input to the local pipe until presentation, median latency was 19.48 ms and the 95th percentile was 25.48 ms. These measurements describe the integrated renderer. The prior compositor fixture still lacks matched live content updates.

## Sample-driven overview updates

In 0.8.24 a hardware or workload notification can share the retained paint path with pointer motion and the display clock. A device-catalog comparison protects the cached graph labels and adapter controls. A data change that alters the content or dimensions of an ImGui tooltip still requests layout. During a middle-button grab, the pin records which observations underlie the last drawn viewport. A stationary grab can therefore sleep across publications that leave those observations and the ranked peaks unchanged.

On virtual 119.85 Hz KWin, the six-row replay presented 600 distinct positions with zero discards over five seconds in both versions. Each run warmed 35 seconds of history, used 100 ms hardware samples and had a 30-second viewport. The median presentation interval was 8.344 ms. Both versions recorded zero scans, chart tessellations and history uploads on all 550 animation-only paints. The 50 sample-triggered paints uploaded 10,400 history bytes in total in each run.

| Traced window | 0.8.23 | 0.8.24 |
| --- | ---: | ---: |
| Full layouts while following live | 50 | 0 |
| Median paint duration on a sample update | 636 µs | 438 µs |
| Submissions / layouts during the middle-button drag | 278 / 40 | 238 / 1 |
| Submissions / layouts with the middle button then held still for two seconds | 20 / 20 | 1 / 1 |
| Submissions after release at a stationary pin / while minimized | 0 / 0 | 0 / 0 |

The remaining held-grab layout coincided with a four-second workload scan. An open contributor tooltip checks its ranking against catalog publications. Separate untraced runs measured 8.36% and 8.31% of one core while following, 6.12% and 5.84% during the drag, 0.73% in both stationary pins, and 0.72% and 0.66% in the closed tray. Both closed trays averaged 50 voluntary context switches per second.

On the physical 3840 × 2160, 119.88 Hz display at 2× scale, the updated replay presented 359 distinct positions in three seconds at a median spacing of 8.343 ms with zero layouts or discards. During 3.65 seconds of dragging, submitted presentations fell from 250 to 214 and full layouts fell from 37 to one. All 220 moves in the updated run could be matched individually to their displayed capture position. Median pipe-input-to-presentation latency was 17.93 ms and the 95th percentile was 25.25 ms, compared with 19.48 and 25.48 ms in the previous run. The stationary pin and minimized window each presented zero frames in both versions.

| Physical replay, one traced run per binary | ProcGlass CPU, 0.8.23 → 0.8.24 | Whole-desktop KWin CPU, 0.8.23 → 0.8.24 |
| --- | ---: | ---: |
| Live | 10.53% → 10.77% | 15.53% → 17.39% |
| Drag | 7.71% → 6.64% | 14.22% → 16.96% |
| Pin | 0.80% → 0.86% | 9.86% → 10.45% |
| Minimized | 0.71% → 0.77% | 10.96% → 12.39% |

All eight full-window comparisons matched a fresh layout after publishing new readings, including late VRAM data, at 1× and 1.25×. The interaction test covers a renamed adapter, arrival of a second GPU, numeric changes on publication, and a later sample outside a moving pin. Both Clang presets passed all 25 tests. The native Plasma lifecycle check passed for replay and live Linux capture, including minimize, restore, renderer destruction and recreation on tray reopen, and continued sampling.

## Hardware inspection tooltips

Version 0.8.25 draws the hardware popup in local coordinates and moves it with a Vulkan translation. A workload scan, changed catalog, missing reading or newly hovered core can change its text. A move inside the same core sample and band reuses the glyphs. The popup uses the existing 256 KiB window geometry budget. A tooltip larger than the available viewport uses an ImGui window so its usual clipping applies. Entering the chart from another control, resizing, opening Settings and changing keyboard focus still go through ImGui.

Two Clang Release binaries ran the same 100 ms hardware and four-second workload replay in a 1200 × 820 window. On virtual KWin at 119.85 Hz, the pointer rested over a live plot for 4.5 seconds, then a middle drag pinned the range. The probe sent 216 pointer moves across the six chart rows and across historical workload scans at roughly 17 ms intervals. CPU figures are percentages of one logical core from one traced run per binary.

| Virtual replay measurement | 0.8.24 | 0.8.25 |
| --- | ---: | ---: |
| Live hover presentations / full layouts | 540 / 2 | 539 / 0 |
| Pinned scrub presentations / full layouts | 250 / 250 | 214 / 0 |
| Pointer-only paints / full layouts | 197 / 197 | 211 / 0 |
| Median pointer-only paint duration | 667 µs | 479 µs |
| ProcGlass / KWin CPU during scrub | 8.62% / 9.83% | 6.02% / 9.36% |
| Presentations in a two-second stationary pin | 2 | 1 |
| Minimized presentations | 0 | 0 |

Neither binary scanned or uploaded chart history during the pinned scrub. The updated binary presented all 214 scrub submissions. A workload publication can still prompt a stationary popup to check its displayed names and ranks.

On physical 3840 × 2160 KWin at 119.88 Hz and 2× scale, 536 live hover frames reached presentation in 4.5 seconds with five discards. All 495 animation-only paint attempts performed zero layouts, plot scans, tessellations and history uploads. A 3.65-second pinned scrub presented 213 of 215 submissions, with zero layouts and zero history transfers. ProcGlass used 6.93% of one core and whole-desktop KWin used 15.31%. Each resolved pointer move was sent through an app-local input pipe. Across 213 moves with a single matching presented input frame before the next input, the median interval from send to presentation feedback was 17.35 ms and the 95th percentile was 24.64 ms. This measures software input delivery through compositor presentation. The subsequent two-second stationary pin and minimized window each submitted zero frames.

At 1× and 1.25× display scale, 13 full-window comparisons per scale covered all six charts, zero through three contributors, workload scan changes, measured and missing per-core intervals, hits on a 16-core stack, inter-row gaps and near-edge popup placement. The reference used regular ImGui windows and allowed their automatic sizing to settle. The resident and stock-backend paths each passed all 26 comparisons, with at most 268 differing pixels in an image and a maximum of two RGB levels per channel. Both Clang presets passed all 25 tests, including a short viewport whose 12-core tooltip requires native clipping.

## Selected intervals and ranked contributors

In 0.8.26, the selected interval, its boundary and the moving hover cursor all use the capture-time plot coordinates. With a selection and the pointer outside the charts, the footer and readings stay at the pinned observation. Interval summaries, ranked contributors and the observed workload list can reuse their existing geometry across pointer moves. A publication checks the captured ranges and catalog that supplied the inspector. A change to those inputs triggers a fresh layout. The expanded workload charts still have additional cursor-dependent values, peaks and coverage text.

On a virtual 119.85 Hz KWin output, a 1200 × 820 Release replay received 216 pointer moves across six hardware rows at roughly 17 ms intervals. A left drag had selected about 5.3 seconds of CPU activity and opened the ranked contributor list. Both binaries continued to collect 100 ms hardware samples and four-second workload scans.

| Virtual selected interval, one traced run per binary | 0.8.25 | 0.8.26 |
| --- | ---: | ---: |
| Presentations / layouts during the scrub | 248 / 248 | 215 / 1 |
| Pointer-only paints / layouts | 197 / 197 | 214 / 0 |
| Median pointer-only paint duration | 736 µs | 501 µs |
| ProcGlass / KWin CPU during scrub, percent of one core | 9.33 / 10.62 | 6.39 / 9.26 |
| Submissions in two seconds stationary / 1.5 seconds minimized | 0 / 0 | 0 / 0 |

All 215 submissions reached presentation. One publication-triggered paint refreshed the layout. Neither version scanned, tessellated or uploaded history during the scrub.

The physical 3840 × 2160, 119.88 Hz run at 2× scale selected a 1.144-second interval. All 215 scrub submissions reached presentation in 3.65 seconds. Across 214 pointer-only paints, layouts, plot scans, tessellations and history-buffer bytes were zero. ProcGlass used 6.38% of one core and whole-desktop KWin used 14.39%. For 215 pointer moves matched to one displayed input frame before the next move, median app-local input to compositor presentation was 17.13 ms with a 24.33 ms 95th percentile. The following two-second stationary and minimized windows each submitted zero frames.

Both Clang presets passed 25/25. The interaction test preserves the selection across rows, refreshes the contributor list on a catalog change even with hover contributors disabled, expires the selection at the retention boundary and verifies the native tooltip for a truncated device name in a compact chart header. Thirty-two comparisons against fresh ImGui frames covered selected points and intervals, CPU, RAM and GPU focus, both inspector lists, clipped narrow layouts and a pointer outside the charts. The resident and stock-backend paths were compared at 1× and 1.25×. No image differed in more than 118 pixels or by more than two RGB levels per channel.

## Expanded workload inspection

In 0.8.27, inspecting an expanded job or service updates its charts and the hardware charts at the same capture time. Each job has CPU, read/write I/O and resident memory. A service has CPU and I/O. The tooltip keeps the selected job, service or member as its scope. The inspector retains row positions and numeric fields until the layout changes. It owns a copy of the inspected workload interval, so moving within a scan reuses its values. A newly published catalog can change the inspector. Moving into or out of a gap can also add or remove a CPU coverage line and change the window’s scroll extent.

A virtual KWin 119.85 Hz replay used a 1200 × 820 window, 100 ms hardware samples and four-second workload scans. A CPU interval selected early in capture opened the ranked job list. A probe moved across CPU and storage in the expanded job, including into the gap before its first scan.

| Virtual replay, one traced run per binary | 0.8.26 | 0.8.27 |
| --- | ---: | ---: |
| Scrub presentations / layouts | 225 / 225 | 194 / 14 |
| Pointer-only paints / layouts | 178 / 178 | 190 / 12 |
| Median pointer-only paint duration | 765 µs | 549 µs |
| ProcGlass / KWin CPU during scrub, percent of one core | 9.98 / 12.47 | 7.64 / 12.08 |
| Submissions while stationary for two seconds / minimized for 1.5 seconds | 20 / 0 | 1 / 0 |

A second virtual run selected a job after 39 seconds of capture. A middle drag over its running-time chart traversed 1.9 seconds of history in both directions. All 95 paints reached presentation with zero layouts, plot scans, tessellations and history uploads. The stationary view submitted zero frames in the following two seconds. A separate Ctrl-wheel gesture in the same run eased the viewport from 30 to 15 seconds. Of 18 animation-only paints during zoom, 10 ran layout. Changes of scalar aggregation width also caused 140 plot scans and 203,840 history bytes across those 18 paints. These costs are specific to zoom in this measurement.

On the physical 3840 × 2160 output at 119.88 Hz and 2× scale, the replay collected 39 seconds of history before the window opened. A selected CPU interval opened the highest-ranked job, and an app-local input pipe sent moves across its CPU, storage and resident charts. All 215 submissions during the 3.65-second scrub reached presentation. One publication refreshed the layout. All 213 pointer-only paints recorded zero layouts, plot scans, tessellations and history bytes. Median pointer-only paint took 636 µs. ProcGlass used 8.29% of one core and whole-desktop KWin used 15.05%. Across 216 input moves individually matched to feedback before the next move, median software input to presentation was 17.71 ms and the 95th percentile was 25.32 ms. A subsequent two-second stationary pin submitted one frame, and the minimized window submitted zero.

Both Clang presets passed all 25 tests. The interaction test compares the numeric, plot and popup vertices after moving across rows and panning with a job open. It also checks a gap and catalog invalidation. The resident and stock UI backends each passed 16 full-window image comparisons against fresh layouts at 1× and 1.25×. The fixtures covered ranked jobs, selected-disk services, selected points and intervals, zero to three contributors and peak labels, and hovering over either the hardware or workload view. The largest difference was one RGB level per channel, affecting at most 183 pixels in a frame. The native Plasma lifecycle check passed for replay and live capture, including minimize, restore, close-to-tray, sampling while hidden and reopening.

## Fine zoom with a held modifier

In 0.8.28 each interval ring keeps an eight-byte lower bound on the duration of a reading with a predecessor. Appending a reading and publishing a snapshot update that bound. Expiring old history can leave it conservatively low until the ring is cleared or refilled from empty. At a finer bucket width, all observations keep their original spans throughout a zoom. A newly arrived shorter observation can cause aggregation again. Clipping the oldest observation cannot make it join a predecessor. The Ctrl key and the consumed vertical wheel input allow a running zoom to reuse the layout. New wheel events and key transitions still reach ImGui.

Two Clang Release runs used the virtual 119.85 Hz output, 100 ms hardware replay, four-second workload scans and a 1200 × 820 window. After 39 seconds a keyboard pin opened a ranked job, then the pointer moved to its CPU chart. Holding Ctrl during a four-notch wheel gesture halved the viewport from 30 to 15 seconds. The median presentation spacing during easing was 8.344 ms in each run.

| Expanded job, one traced zoom per build | 0.8.27 | 0.8.28 |
| --- | ---: | ---: |
| Distinct left-edge positions | 21 | 21 |
| Animation-only paints / layouts | 18 / 10 | 17 / 0 |
| Animation-only plot scans / tessellations | 140 / 0 | 0 / 0 |
| Animation-only history upload | 203,840 bytes | 0 bytes |
| Median animation-only paint | 715 µs | 617 µs |
| All zoom submissions / presentations | 24 / 24 | 22 / 22 |

Five layouts in the updated run processed key, wheel or sample events. An immediate follow-up middle drag over the open job presented all 95 paints with zero layouts and history work. A two-second stationary pin submitted no frames. Both Clang presets passed all 25 tests. The scalar test compares each displayed span and its peak against a fresh batch reconstruction through arbitrary zoom widths, a clipped oldest reading, publication, wraparound and the arrival of shorter samples that can share a bucket.

## Four-offset accuracy at arbitrary zoom

The four-offset Wayland prototype previously matched fresh images when the requested displacement fell exactly on a quarter pixel. A 0.8.28 full-window fixture tested positions between those offsets. It used the real Vulkan scalar painter, six hardware charts, grid, readouts, peak labels, a stationary pointer and contributor tooltip. The latest sample advanced by 100 ms between two capture states. The fixture requested displacements corresponding to 0, 8, 17, 42 and 83 ms of motion at 30-second and 17.347-second zoom. The latter is an arbitrary supported zoom duration.

In each pair the reference rendered the requested viewport. The second render kept the same visible observations, fonts, grid and overlays. For chart geometry alone it snapped horizontal displacement to the nearest quarter of a *physical* pixel. For a displacement of x physical pixels the difference was round(4x)/4 − x. This measures the raster-position error in isolation and gives the proposed integer crop its choice of the nearest prepared phase. Both renderers used the same clip and draw order. It costs no FIFO queue latency in this accuracy test.

| Output and raster size | Zoom | Pixels differing by more than two RGB levels, min–max across four off-grid poses |
| --- | ---: | ---: |
| Virtual KWin 1×, 1024 × 680 | 30 s | 18,809–19,792 |
| Virtual KWin 1×, 1024 × 680 | 17.347 s | 9,918–11,899 |
| Virtual KWin 1.25×, 1280 × 850 | 30 s | 26,909–30,341 |
| Virtual KWin 1.25×, 1280 × 850 | 17.347 s | 0–18,470 |
| Physical KWin 2×, 2048 × 1360 | 30 s | 64,247–74,900 |
| Physical KWin 2×, 2048 × 1360 | 17.347 s | 39,909–42,053 |

All six on-grid control pairs matched exactly. The virtual comparisons used KWin captures of the full application window. The physical run opened a 1024 × 680 window on the 3840 × 2160, 119.88 Hz output and read back its own Vulkan swapchain image before presentation. The physical comparison therefore excludes any subsequent display processing by KWin. The largest channel difference on each output was 234. At 1.25× and the 17.347-second zoom, the 17 ms pose was only 0.004 physical pixels from a prepared offset and stayed within two levels. Its neighbors exceeded the tolerance.

**Decision.** Keep retained Vulkan for arbitrary motion. The four-offset integer-crop scheme loses the accepted chart fidelity between its prepared offsets, even with exact overlays. Its previously measured input queue and memory costs give additional reasons to decline this version. R-043 still calls for a matched physical measurement of the client and KWin with equivalent live sample and overlay preparation. The image experiment establishes the fidelity decision independently of that outstanding cost comparison.

## Settled Settings dialog

In 0.8.29 a settled Settings modal retains its draw data above the moving chart layers. The modal still receives pointer and keyboard input. Its opening and closing animation, focus restoration, delayed tooltip, nested popup, active controls and changes in content size can request layout.

| Virtual 119.85 Hz Release replay | 0.8.28 submissions / layouts | 0.8.29 submissions / layouts |
| --- | ---: | ---: |
| Following live with Settings open for 2.4 s | 288 / 288 | 288 / 0 |
| Stationary hover in Settings for 2.4 s | 286 / 286 | 284 / 0 |
| Pinned with Settings open for 2.2 s | 22 / 22 | 2 / 2 |

Both live runs received 24 samples per interval. In 0.8.29 the 264 and 260 animation-only frames recorded zero layouts, plot scans, tessellations and history uploads. The pinned window received 22 samples with zero animation-only frames. Both Clang CTest presets passed 25/25. The interaction test compares the chart and modal vertices, keeps pointer input with the modal and verifies closing it.

Fresh and retained full-window images matched at 1× and 1.25× with a settled dialog, including its dim background and close tooltip. The 32 pairs cover wide and narrow layouts, light and dark themes, UI/font scale settings of 100/100% and 110/115%, all four peak/contributor settings, and both the resident and fallback UI buffer paths. The fallback check presented the target state four times before capture to allow the compositor to pick it up. Vulkan validation reported no errors.

## Stationary controls and chart labels

In 0.8.30 a stationary pointer can rest on labels, legends and window controls while the chart continues moving independently. Native tooltip display waits for ImGui's mouse or keyboard delay. New pointer input returns to ImGui when a native tooltip owns placement.

| Stationary pointer, 2.4 s at virtual 119.85 Hz | 0.8.29 layouts | 0.8.30 layouts | 0.8.30 submissions |
| --- | ---: | ---: | ---: |
| Settings gear | 288 | 0 | 288 |
| Legend | 288 | 0 | 287 |
| Chart identity column | 287 | 0 | 287 |
| Edit graphs | 288 | 0 | 288 |

Each interval received 24 hardware samples. All 1,054 animation-only frames on the new binary recorded zero layouts, plot scans, chart tessellations and history uploads. Sixteen fresh-versus-retained image pairs at 1× and 1.25× covered chart text, a delayed Settings hint and a title-bar hint with both themes and compact and wide layouts. Their largest difference was one RGB level. Both Clang CTest presets passed 25/25 and Vulkan validation reported no errors.

A separate physical 119.88 Hz run exercised the shipping Release executable with the real Linux collector. In six seconds, KWin presented 712 of 719 submissions with 711 distinct left-edge times. Presentation spacing was 8.342 ms median and 8.427 ms p95. All 659 animation-only paints skipped layout, scans, chart tessellation and history uploads. The tray and minimized three-second intervals each received 30 samples and submitted zero frames. The physical run had tracing enabled and is a cadence check.

## Settled menus and clipped inspection

ProcGlass 0.8.31 can reuse the geometry of a settled dropdown, including a nested theme menu. New input goes back to ImGui while the popup owns it. A native inspection tooltip that exceeds the usable viewport can remain on screen until the inspected contents change. Opening, replacing or closing a popup, fitting its contents and moving keyboard focus can each change its layout.

On a virtual 119.85 Hz KWin output with the theme menu open above Settings, 0.8.30 submitted 287 frames and ran 287 layouts in 2.4 seconds. Version 0.8.31 submitted 288 frames and ran zero layouts. Its 264 animation-only frames recorded zero history scans, tessellations and history bytes. Both runs collected 24 samples. Escape closed the dropdown and a second Escape closed Settings. Sixteen fresh-versus-retained full-window comparisons matched exactly at 1× and 1.25× with the theme or GPU adapter menu open, including light/dark themes and enlarged font and UI scales. Both Clang presets passed 25/25, including oversized native core tooltips and selection from the nested menu. Vulkan validation reported no errors.

## Peak label caching

In 0.9.3, a hardware or workload chart keeps the ranked observations, formatted and measured labels, and glyph quads. Each label records where it fits relative to its marker or an earlier label. The solver tracks the distance to the horizontal clamp, cursor and overlap boundaries it tested, including rejected placements. Scrolls within that distance replay the same choices at the new positions. A changed candidate, scale or boundary can trigger a new solve. The glyphs use integer text origins while the peak markers follow the fractional time transform.

Two matched ten-second Clang Release runs used KWin 6.8.4 with a private 119.85 Hz NVIDIA output, scale 1, a 1200 × 820 overview with six live charts, a 30-second viewport, one peak per chart, a stationary pointer and hardware publication every 100 ms. Each process warmed for 31 seconds. The thread CPU clock covered paint entry through presentation return. Each row includes frames where the scrolling edge crossed an observation boundary. Per-frame tracing was disabled in the timing runs.

| Render-thread mean | 0.9.0 | 0.9.3 |
| --- | ---: | ---: |
| Animation-only paint, 1,099 frames per version | 389.2 µs | 353.2 µs |
| Hardware publication paint, 100 frames per version | 442.5 µs | 412.6 µs |

A separate 0.9.3 trace recorded 1,099 animation-only frames. Across all six rows, 1,041 frames reused every peak ranking, formatted value, width, glyph run and placement. The remaining frames performed 38 rankings, seven formats, seven measurements, seven glyph preparations and 35 placement solves. The row caches and their reserved glyph storage occupied 10,212–10,248 bytes. The mean scroll-only saving in this pair was 36.0 µs. The group’s 100 µs target applies to the integrated renderer.

Native Vulkan comparisons against a separate build of 0.9.0 covered 16 hardware overview poses and 16 expanded workload poses with peak counts zero through three, including compact geometry, fractional scroll and a stationary cursor. All workload pairs and the scale-1 overview agreed within one RGB level. On the compact 1.25× overview, comparisons between the fresh and retained rendering paths differed by more than two levels at three to nine pixels, including a pose with peak labels off. Running both paths on both versions reproduced these differences on 0.9.0. Comparing matching paths across versions gave a maximum difference of one level on all eight compact poses. Vulkan validation reported no errors.


## Retained chart annotations

Version 0.9.5 stores tick captions, peak markers, leader lines, label backgrounds, dividers, selections and inspection marks in one lazily allocated 512 KiB device-local arena. Each mark keeps its original vertices and a translation. Text snaps to the same glyph origin as ImGui. A bounded CPU mirror supplies changed shapes, up to 640 marks. The ordinary draw-list path handles overflow and unsupported draws. A miss can repack later marks when the replacement has a different size. Consecutive marks share buffer bindings and clipping. Each mark still issues an indexed draw in this version.

A private 119.85 Hz KWin session displayed the 1200 × 820 six-chart Release overview, with a 30-second history, a peak per chart, a stationary pointer and hardware publication at 100 ms. After 31 seconds warm-up, the ten-second thread-CPU run measured **329.6 µs** across all 1,099 submitted animation-only frames. The 100 publication frames averaged **372.8 µs**. Separate observations of 0.9.0 and 0.9.4 averaged 389.2 and 328.6 µs respectively. This increment removes repeated geometry work while leaving the matched group target to R-046.

| Scroll-only frame | CPU run, frames | Mean render-thread CPU | Separate trace, frames | Median annotation upload | Median numerical readout upload |
| --- | ---: | ---: | ---: | ---: | ---: |
| Same time caption and readout revision | 861 | 312.7 µs | 858 | 0 B | 0 B |
| Numerical readout crossing | 100 | 460.9 µs | 100 | 0 B | 13,892 B |
| Time caption rounding crossing | 138 | 340.4 µs | 141 | 2,024 B | 0 B |

Of the 858 frames with unchanged caption and readouts, 782 copied zero annotation bytes, 72 updated one 92-byte line, and four crossed label or tick layout boundaries. A diagnostic run confirmed that a leader changes length as the peak moves past the point where its label clamps to the chart edge. Every scroll-only frame had zero grid uploads and zero streamed plot vertex/index bytes. The separately counted annotation and numerical readout uploads are included above.

KWin image comparisons covered 16 overview, 16 expanded-workload and 16 navigation poses across 1× and 1.25×. They included zero to three peaks, pan in both directions, eased zoom in and out, selection, clipping and hover. Eight navigation poses exercised retained motion and eight used the same full-layout fallback as the reference. All 48 differed from the previous retained rendering by at most 1/255 per RGB channel. Against a fresh 0.9.0 layout, the compact overview and navigation comparisons retained pre-existing readout differences (up to 9 and 37 pixels respectively). The navigation before/after masks of pixels differing by more than two levels were identical. Vulkan validation reported no errors. Both Clang CTest presets passed 25/25.

## Reusable Vulkan drawing commands

Each swapchain image owns its drawing command pool, a recorded primary command buffer and a persistently mapped table of draw parameters. ProcGlass waits for that image’s previous submission fence before writing the table. The chart shader reads the time range and edge samples from it. Indexed indirect draws select the current vertices and instances. A scalar series has two indirect ranges so its capture ring can wrap without a new recording. The same mechanism moves overlays and changes glyph counts or index offsets in numerical readouts.

ProcGlass records a new drawing command buffer when the viewport, scissor, pipeline, buffer bindings, texture bindings or draw order change. A resize retires the image resources after device idle. A backend texture update invalidates saved recordings, including when a descriptor handle is recycled. Changed history or geometry gets a separate transfer command buffer in the same submission. A scroll frame with clean geometry submits the reusable drawing buffer alone.

The reusable path covers scalar hardware charts, grids, annotations, normal window text, retained readouts and translated tooltips. Stacked-core draws, expanded workload series, custom ImGui callbacks and texture updates use the existing fresh recorder. Devices without indirect first-instance support or suitable coherent parameter memory also use that recorder. The per-image parameter allocation grows to the next power of two, up to 1,024 entries of 176 bytes. A usual six-chart window needs 64 or 128 entries per active image.

The first alternating six-chart Release comparison measured 362.5 to 240.0 µs per submitted scroll-only frame across 2,197 frames per version. A repeat with the fractional-framebuffer viewport fix measured 340.7 to 243.3 µs across 2,198 and 2,197 frames. Both runs included all numerical readout and caption transitions. In the first trace, 1,092 of 1,099 scroll-only frames reused their drawing commands, 100 crossed a numerical readout and 851 needed no transfer command buffer. The median parameter write was 11,440 bytes. At 1× and 1.25× all 48 overview, workload and navigation screenshots matched 0.9.5 pixel for pixel. The physically wrapped ring test changed window size, crossed the low 32 bits of capture time, and compared fresh and reused Vulkan draws. A separate resize comparison against ImGui geometry stayed within two RGB levels per channel. The validation layer confirmed synchronization, object lifetime and core checks were active.

### Reusing hardware observations between boundaries

During ordinary live following, the renderer also retains the prepared readings and scalar draw ranges while both edges of the viewport stay inside the same observations. It computes the next boundary from the aggregate history and each displayed device’s own history. An independently sampled VRAM or disk reading can end that interval before the next aggregate CPU observation. A new publication, an exact boundary, a gap inside history, hover, selection, zoom or a layout change takes the ordinary preparation path. Time, peak placement, clipping and caption rounding continue to advance at every presented pose.

A headless regression crosses a VRAM boundary 55 ms after the aggregate observation begins, compares readouts and plots with a fresh layout, and checks that a new publication forces preparation. At 1× and 1.25×, all 16 additional native pose comparisons with observation reuse enabled and disabled were pixel-identical. All 48 overview, workload and navigation screenshots matched 0.9.5 exactly.

### Release qualification

The matched comparison used Clang Release on an i7-5820K and RTX 3080 Ti. A private KWin 6.8.4 session ran at 119.85 Hz. Both versions displayed the same six live charts in a 1200 × 820 window with a 30-second viewport, one peak per chart, a stationary pointer and hardware publication every 100 ms. Each process warmed for 31 seconds before the ten-second measurement. With A denoting 0.9.0 and B denoting 0.10.0, the eight timing runs ran in the order ABBA BAAB.

The CPU clock measured the render thread from paint entry through presentation return. Every submitted animation-only frame counted, including crossings that changed a readout or caption. Publication frames were measured separately. Additional runs used the uninstrumented executables for whole-process CPU and the work trace for command reuse and uploads.

| Render-thread CPU | 0.9.0 | 0.10.0 | Saving |
| --- | ---: | ---: | ---: |
| Mean per scroll-only frame | 388.2 µs (4,396 frames) | 245.4 µs (4,395 frames) | **142.8 µs (36.8%)** |
| Mean per hardware publication frame | 437.1 µs (400 frames) | 347.9 µs (400 frames) | 89.2 µs (20.4%) |

Individual scroll-only means were 374.5, 388.3, 386.8 and 403.2 µs on 0.9.0 and 239.4, 250.8, 247.7 and 243.5 µs on 0.10.0. Both four-run blocks exceeded the 100 µs target.

The uninstrumented processes used **8.72% and 6.77% of one core** respectively over ten seconds at 119.85 Hz. Resident memory at the end of those runs was 241.4 and 242.1 MiB respectively.

The separate 0.10.0 trace contained 1,099 scroll-only submissions. Of those, 999 reused the prepared hardware rows and 100 updated numerical readout geometry. The renderer reused the drawing command buffer 1,092 times and recorded it seven times. On 825 frames it submitted without uploading geometry or history. Updating the mapped drawing parameters still cost a median 11,440 bytes written per scroll-only frame.

On the physical 3840 × 2160 display at 119.88 Hz, Wayland presentation feedback paired each submitted live pose with its display timestamp over six seconds. Both versions showed a median of 12 distinct viewport positions between hardware publications.

| Physical KWin measurement | 0.9.0 | 0.10.0 |
| --- | ---: | ---: |
| Distinct live poses shown / submitted | 719 / 719 | 720 / 720 |
| Discarded live frames | 0 | 0 |
| Live presentation spacing, median / p95 | 8.342 / 8.431 ms | 8.342 / 8.416 ms |
| Middle-button pan latency, median / p95 (95 inputs) | 13.81 / 18.00 ms | 10.72 / 16.37 ms |
| First visible change of eased zoom, median / p95 (16 inputs) | 21.12 / 45.16 ms | 27.43 / 34.62 ms |

Interaction latency ran from SDL input injection in the test window to presentation of the first matching changed viewport. All inputs were matched. Zoom had a 6.3 ms higher median and a 10.5 ms lower p95 in this run. The pan had zero discards on both versions. During zoom KWin discarded one frame on 0.9.0 and zero on 0.10.0. Both versions submitted zero frames during the measured pinned, minimized and tray intervals while continuing to collect 30, 31 and 20 hardware samples respectively.

Clang Debug and Release each passed 26/26 CTest cases. The native Vulkan run enabled core, synchronization and object-lifetime validation and reported no warnings or errors across swapchain resizes, wrapped rings, overview, workload, navigation and transitions to fresh recording.

## Follow-up Callgrind profile of 0.10.0

The ten-second replication used the original six-chart workload at 60 Hz. In the primary live capture, 0.9.0 recorded 189.7 million instructions and 421 calls to the presentation routine. Version 0.10.0 recorded 113.5 million instructions and 401 calls, a **37.2% reduction per call**. The independent repeat showed a **38.2% reduction per call**. Both minimize paths recorded zero calls in both versions. Three separate eight-second native runs per version put median whole-process CPU at 4.91% and 5.16% of one core. The 60 Hz timing runs showed no reduction in whole-process CPU.

Separate native probes measured two 12-second intervals per version at 119.85 Hz after 32 seconds of warm-up. They recorded 2,637 and 2,636 submitted scroll-only frames respectively. Stage probes averaged **362.0 µs in 0.9.0 and 256.3 µs in 0.10.0**. The single-clock Release qualification above used longer combined windows and fewer probe points.

| Render-thread stage at 119.85 Hz | 0.9.0 | 0.10.0 |
| --- | ---: | ---: |
| Paint setup | 5.4 µs | 5.8 µs |
| Advance the view and update readings | 33.7 µs | 20.0 µs |
| Place series, overlays and captions | 62.0 µs | 26.8 µs |
| Acquire the image and check its fence | 34.2 µs | 35.3 µs |
| Prepare UI and uploads | 24.1 µs | 4.4 µs |
| Build the draw plan and write parameters | — | 13.9 µs |
| Record commands and restore draw lists | 70.6 µs | 11.2 µs |
| Reset the fence and submit | 56.5 µs | 63.0 µs |
| Queue presentation | 75.5 µs | 75.9 µs |

Acquisition, submission and presentation together accounted for **174.2 µs**, or **68%** of the remaining CPU time in 0.10.0. That includes Vulkan driver and Wayland presentation work on the render thread. The 240 much costlier frames with a numerical readout change averaged **391.9 µs**, versus **242.7 µs** across the 2,396 scroll-only frames with unchanged values. Each group includes caption changes. [Interactive stage and function breakdown](callgrind-0.10.0.html)

The 119.85 Hz Callgrind pair collected only inside animation-only paints. Instructions per presentation call fell from **302,185 to 135,287** across 1,109 and 1,102 calls, a **55.2% reduction**. In 0.10.0, NVIDIA libraries accounted for about 44,167 exclusive instructions per call. Among ProcGlass routines, draw-plan construction, cached command preparation and overlay queuing remain visible. At inclusive cost, `VulkanUi::describe` averaged 13,686 instructions per presentation call, `CachedDrawing::prepare` averaged 13,173 and `VulkanMarks::queue` averaged 9,565 across all marks. Callgrind measures user-space instructions. The stage timings above also account for CPU consumed in kernel calls on the render thread.

## Partial window damage on physical KWin

ProcGlass 0.12.18 was compared against its full-window presentation path on
KWin 6.8.4 with an RTX 3080 Ti and NVIDIA driver 620.85.02. The physical HDMI
output stayed at 3840 × 2160 and 119.88 Hz with HDR enabled. Both modes used
the Clang Release executable, the 1200 × 820 logical six-chart overview, a
30-second viewport, animations enabled and 100 ms hardware sampling with
workload capture disabled. Each mode warmed for at least 31 seconds, then
ran two six-second measurements at 2× and 1.25×. The order was reversed
between scales. The full-window reference disabled incremental present
with `PROCGLASS_FULL_WINDOW_DAMAGE=1`.

| Display scale | Mean KWin repaint area per pass, full → partial | KWin GPU ms/s, full → partial | P95 interval, full / partial |
| --- | ---: | ---: | ---: |
| 2× | 7.22 → 5.46 million pixels (24% lower) | 80.4 → 61.6 ms (23% lower) | 8.397–8.417 / 8.409–8.423 ms |
| 1.25× | 6.73 → 5.75 million pixels (15% lower) | 78.5 → 69.9 ms (11% lower) | 8.411–8.422 / 8.382–8.406 ms |

A temporary KWin effect passed the paint through, counted the union of
rectangles in the device repaint region and bracketed the scene call
with an asynchronous OpenGL elapsed-time query. The repaint region
includes buffer repair and other desktop damage. GPU time covers KWin's
scene paint, including any visible desktop activity, and excludes ProcGlass
Vulkan rendering and later work such as scanout. GPU clocks and desktop
activity varied between windows. The area reduction was observed at both
scales, and GPU-time savings are specific to these runs.

Across 5,752 presentation feedback records in the measured windows, no
frames were discarded and no spacing exceeded 12.5 ms. Partial damage
was used on about 75% of live frames at both scales. In the shorter
preliminary comparison one 1.25× partial frame reached 16.639 ms. The
gap did not recur in the warmed comparison.

An independent physical HDR check compared each composed app rectangle
against a full scene repaint of the same latched window contents. All
44 RGB comparisons matched exactly at the readback precision, including
the replay's peak exits and time-ruler crossings, hover entry and exit,
resize, and a live change to 1.25×. Hardware publication, pointer input
and window-change paints used full damage in the trace. Parked and
minimized windows submitted zero frames in 1.1-second sample spans and
resumed on return to live or restoration. The display configuration was
restored after each run.

The Wayland validation-layer traces showed partial-only buffer damage at
both scales and whole-window damage in the reference mode. A private
Wayland run filtered the optional device extension from enumeration and
the application continued presenting full frames. An X11 run also
presented full frames. Clang Debug and Release each passed 27/27,
including fractional pixel rounding, invalid extents, observation
crossings and fresh-publication fallback.

Raw comparisons, protocol logs and temporary measurement code are under
`build/profiles/present-damage-0.12.18/`.

A native SDL EGL window retained the full-surface workaround even with
the Vulkan opt-in property present. The separate Plasma tray smoke
test timed out waiting for restoration by tray activation in 0.12.17
and in both 0.12.18 modes. Native KWin minimize and restore and
ProcGlass's sampling and presentation behavior were verified separately.

## Scrolling text

In 0.18.65, time ticks and moving peak labels keep their fractional horizontal positions during live following, panning and zooming. Vulkan translates the existing glyph mesh, including on its first frame. Linear filtering can soften the text between pixels. Vertical positions, fixed readouts, edge-clamped labels and labels on a paused timeline keep ImGui’s whole-pixel alignment.

On 2027-01-02, a Linux Clang Release replay used Xvfb and Vulkan lavapipe at 1×, a 1200 × 820 window, a 30-second viewport and 100 ms samples. In consecutive captures where the grid moved, the −15.0 s tick stayed pixel-identical in 103 of 183 comparisons with 0.18.64 and zero of 179 with 0.18.65. The fixed GPU adapter caption stayed identical in both runs. After pausing, the tick matched the snapped glyphs from 0.18.64 pixel for pixel. Physical display pacing was not measured.
