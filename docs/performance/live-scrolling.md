# Live scrolling at 120 Hz in ProcGlass 0.16.0

2026-12-13 · Arch Linux, Plasma Wayland, KWin 6.8.4, Clang 23.1.5 Release. The i7-5820K and RTX 3080 Ti drove a physical 3840 × 2160 display at 119.88 Hz and 2× scale. The client occupied 1800 × 1200 pixels. See the [0.15.19 baseline](monitor-cost.md#live-cpu-by-frame-type), [cursor experiment and implementation](monitor-cost.md#lazy-wayland-cursor-startup) and [overlay replay](monitor-cost.md#resident-peak-connectors).

## What changed in the event loop

GLib was removing and reattaching a watched descriptor around every non-recursive dispatch. This signaled its own wakeup descriptor twice, usually producing one extra loop iteration. ProcGlass now keeps the Wayland and recorder descriptors registered during normal callbacks. If a callback actually enters a nested loop, its source temporarily stops polling until the callback returns. The test queues a reply during dispatch and verifies that the outer loop receives it exactly once.

The sources still share default priority. The Wayland source prepares a read before sleeping and reads or cancels it before dispatch. Recorder eventfd notifications still coalesce at the reader. Both hardware and workload readiness are useful, even if they often produce just one combined paint. SDL still pumps pending input, handles key repeat and flushes Wayland. The timer for an unsuccessful acquisition and X11 polling are unchanged. There is no new timer, thread or per-event allocation.

Two eight-second perf recordings of the main thread counted calls by stack. The comparison starts at 0.15.21, after the cursor and overlay changes.

| Calls per second | 0.15.21 | 0.16.0 |
| --- | ---: | ---: |
| Writes to GLib main wakeup descriptor | 511.5 | 0 |
| Reads of that descriptor | 255.4 | 0 |
| GLib ppoll | 506.9 | 254.5 |
| SDL Wayland readiness check | 255.8 | 254.6 |
| SDL D-Bus poll | 255.8 | 254.6 |
| Recorder eventfd read | 19.9 | 20.0 |

The second syscall run logged a helper timeout. Scheduling and CPU were measured separately. In a preliminary display-only change the empty iteration rate fell from 257 to 19/s in a stationary-pointer pair. Keeping the recorder descriptor registered removed the rest.

A diagnostic link timed the public GLib prepare/query, poll, check and dispatch calls, source callbacks and SDL pump using thread CPU time. In four interleaved ten-second runs after four seconds of warm-up, the loops made 514, 257, 228 and 511 iterations/s respectively. **Empty iterations were 256, 0, 0 and 254/s.** The third run had two helper timeouts and a 796 ms paint gap. Even the pair without timeouts reduced the measured main-thread residual from 30.17 to 22.84 ms/s. The many clocks inflate the absolute cost, particularly on the path that ran twice as often.

| Diagnostic CPU ms/s, means of two runs | 0.15.21 | 0.16.0 |
| --- | ---: | ---: |
| Prepare and query | 2.16 | 1.78 |
| Poll, excluding sleep | 4.89 | 4.00 |
| Check | 6.32 | 5.14 |
| Display read within check | 3.01 | 2.81 |
| Dispatch, including paints and publication | 41.28 | 39.07 |
| SDL pump within dispatch | 7.86 | 7.33 |
| Animation deadline handling within dispatch | 0.33 | 0.32 |
| Main thread outside paint and publication | 27.51 | 22.15 |

The nested rows overlap their parents. Wayland reads averaged 238 and 224/s, cancellations 275 and 19/s. Normal frame callbacks needed no animation deadline. The residual in the longer runs below uses just outer markers.

## Interleaved live runs

Each launch used the same manual Release BPF helper, 100 ms hardware and workload sampling, NVIDIA counters, animations, six visible graphs with one peak per metric and one per temperature series, six tray registrations on a private watcher, and the pointer outside the charts. No validation layer or frame logging. Local diagnostic links stored outer paint and publication times and command counts in a bounded mapping. CPU and scheduled slices came from per-thread scheduler counters. Each launch measured 43 seconds after two seconds of warm-up. CPU is in milliseconds per second, with 1,000 equivalent to one logical core. KWin and Plasma costs are outside these numbers.

| Run | Version | App CPU | Helper CPU | App slices/s | App RSS MiB | Submissions/s | Helper timeouts |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 0.15.19 | 81.72 | 10.09 | 929 | 320 | 118.94 | 1 |
| 2 | 0.16.0 | 77.27 | 11.59 | 433 | 359 | 114.29 | 2 |
| 3 | 0.15.21 | 80.71 | 10.61 | 443 | 319 | 115.36 | 1 |
| 4 | 0.15.21 | 68.85 | 13.18 | 519 | 321 | 114.28 | 3 |
| 5 | 0.16.0 | 65.53 | 8.04 | 505 | 320 | 119.42 | 0 |
| 6 | 0.15.19 | 95.89 | 11.80 | 923 | 321 | 117.90 | 1 |

App CPU averaged 88.81 → 71.40 ms/s across the group. Main-thread CPU outside painting and publication averaged 19.90 → 17.95 → 15.44 ms/s across 0.15.19, 0.15.21 and 0.16.0. Helper RSS averaged 6.2 MiB throughout. Only the overlay slots grew, by 16 bytes each. The variation in helper delays, system load and clocks makes the precise end-to-end saving uncertain.

| Version | Scroll µs | Data µs | Scroll CPU ms/s | Data CPU ms/s | Extra buffer on scroll |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.15.19 | 250 | 414 | 26.75 | 4.72 | 67.0% |
| 0.15.21 | 227 | 401 | 23.27 | 4.93 | 8.2% |
| 0.16.0 | 221 | 403 | 23.37 | 4.45 | 8.2% |

Data paints include hardware or workload publication. Scroll paints have only the animation cause. During seconds 2–13 after launch, 0.15.19 and 0.16.0 submitted 119.55 and 119.82 frames/s and averaged 265/420 and 201/361 µs for scroll/data. During seconds 34–45, with a full 30-second view, they submitted 119.86 and 119.73 frames/s at 229/379 and 249/462 µs. The full-view CPU comparison reversed direction. Lower recording and wakeup counts are more consistent than short-run CPU differences.

Across the six runs the helper received 10.1–12.0 scheduled slices/s. In the timeout-free 0.16.0 run, the painted frames contained 431 distinct hardware and 431 distinct workload end times in 43 seconds. In the other 0.16.0 run they contained 417 and 399. All eight timeouts across the six launches are included above.

## Isolating the GLib change

A separate Clang -O3 socket-pair test used the real Wayland client and server libraries. The server paced replies at 240/s and wrote to the sample eventfd 20 times/s. After 100 warm-up replies, each four-second trial dispatched all 960 replies and 80 sample notifications. There was no renderer, cursor worker or hardware sampling in this test.

| Version in run order | Consumer thread CPU ms/s | Context iterations | Empty iterations |
| --- | ---: | ---: | ---: |
| 0.15.21 | 16.08 | 1,920 | 960 |
| 0.16.0 | 14.95 | 960 | 0 |
| 0.16.0 | 13.39 | 960 | 0 |
| 0.15.21 | 17.89 | 1,920 | 960 |

Both comparisons saved CPU on an equal number of events. The mean difference of 2.81 ms/s is close to the 2.51 ms/s reduction outside paint and publication in the longer live runs. The remaining SDL polls also occur on useful iterations. Skipping those blindly risks deferring fresh input.

## Physical presentation and capture

For presentation checks, separate runs enabled frame tracing and collected KWin presentation feedback. Each row covers 44 seconds after the first second, so it includes both a filling and a full viewport. Paints and presented frames are counted by their respective timestamps within the window. A late submission can be shown outside that window. Sample counts refer to hardware notifications and BPF snapshots delivered during the window. The trace runs have extra logging overhead.

| Version | Submitted | Presented | Shown/s | p95 ms | Gaps >13 ms | Max ms | Hardware / BPF | Helper timeouts |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0.15.19 | 5,119 | 5,115 | 116.24 | 8.409 | 15 | 608.94 | 431 / 409 | 2 |
| 0.16.0 | 4,985 | 4,976 | 113.03 | 8.409 | 28 | 550.48 | 425 / 363 | 6 |
| 0.16.0 with sensor timing | 5,097 | 5,088 | 115.62 | 8.410 | 27 | 550.51 | 433 / 412 | 2 |
| 0.15.19 | 5,268 | 5,267 | 119.62 | 8.409 | 3 | 75.07 | 441 / 441 | 0 |
| 0.16.0 | 5,172 | 5,171 | 117.50 | 8.413 | 10 | 692.39 | 435 / 424 | 1 |
| 0.15.19 | 4,928 | 4,923 | 111.87 | 8.411 | 21 | 942.62 | 424 / 397 | 3 |

In the first pair, the visible right edge advanced between 5,084 of 5,114 consecutive presentations on 0.15.19 and 4,936 of 4,975 on 0.16.0. Both reached the last observation during capture stalls. The first pair's eight gaps over 100 ms coincided with high system I/O pressure. Each helper timeout in that pair generated a missing scan and a procfs fallback. A 100 ms request interval does not guarantee ten readings every second.

The third run bracketed the synchronous reads in [CpuRecorder](../../src/collect/linux/CpuRecorder.cpp) with monotonic timestamps. The two gaps over 100 ms overlapped **562.76 and 440.28 ms waiting in the disk-temperature read**, including time off CPU. Their presentation gaps were 550.51 and 433.70 ms. Across the 45 disk reads touching the measurement window, median wall time was 1.30 ms. The CPU and other hardware read sections took at most 0.13 and 0.85 ms each. Once per second the recorder reads disk temperatures before publishing the sample and handling more BPF replies. Scrolling stops when it has used the last observed data. This explains the two long pauses in this diagnostic. The other traces did not time individual reads.

That same run contained 1,943 consecutive presentations at 119.88 Hz over 16.2 seconds with no gap over 13 ms, spanning the transition to a full viewport. The last pair reversed which build had more gaps. In its final 11 seconds, 0.16.0 delivered 110 hardware updates and 110 BPF snapshots with 1,312 presentations, an 8.416 ms p95 and two gaps over 13 ms. The loop can sustain display refresh when capture keeps up. Moving slow sensor I/O off the capture thread would be a separate change with its own timestamp, coverage and shutdown requirements.

A full-view three-peak replay on the real display removed sensor and helper delays. With six seconds of warm-up and 17 seconds measured, 0.16.0 submitted 2,037 and presented 2,036 frames, 119.66/s with an 8.414 ms p95 and two gaps over 13 ms. All 1,696 unchanged-row scroll paints had zero overlay bytes and zero transfer recordings. GPU timestamps averaged 125 µs per scroll draw and 125 µs per data draw. These GPU queries and fine-grained markers were only active in the replay.

## Other modes and regression checks

The same physical desktop ran each mode once per version with frame logging, a private tray watcher and 100 ms hardware and BPF targets. The runs lasted nine seconds after three seconds of warm-up, or six seconds of warm-up for a diagnostic link that parked the view a second behind live. The build runs measured a four-way parallel compile of twelve Release translation units. Each pair goes from 0.15.19 to 0.16.0. Scheduling counts are a proxy for wakeups. No GPU timestamps were collected in these modes.

| Mode | App CPU ms/s | Helper CPU ms/s | App slices/s | Helper slices/s | App RSS MiB | Submissions | Timeouts |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Tray before opening | 33.94 → 34.15 | 21.45 → 22.56 | 67 → 68 | 13 → 10 | 54 → 53 | 0 → 0 | 2 → 1 |
| Hidden after opening | 33.59 → 30.74 | 10.23 → 14.09 | 79 → 61 | 10 → 9 | 155 → 155 | 0 → 0 | 1 → 1 |
| Parked history | 33.15 → 32.23 | 10.26 → 10.05 | 71 → 78 | 10 → 10 | 343 → 344 | 1 → 0 | 0 → 0 |
| Tray during build | 25.54 → 25.45 | 7.31 → 11.80 | 71 → 76 | 10 → 10 | 54 → 53 | 0 → 0 | 0 → 1 |

The single baseline parked submission was a data update to one row. The time range stayed fixed. Helper RSS was 6.2–6.3 MiB. Build time was 9.25 seconds with ProcGlass absent, 9.24 on the baseline and 9.13 on 0.16.0. These short single trials do not establish any build speedup or a change to tray CPU.

The rebuilt Release sampler-only probe used the default 100 ms interval without workloads, a tray, a renderer or NVIDIA performance counters. In eight seconds after two seconds of warm-up it consumed 7.13 CPU ms/s, 29.4 scheduled slices/s and 38.8 MiB RSS. This probe does not link the desktop loop.

Continuous input used 320 pointer steps at 17 ms spacing and four middle-button drags on isolated KWin at 150% with lavapipe. An initial baseline attempt at three seconds hit the startup history boundary. Repeating with 36 seconds of history made the whole gesture observable. Over 5.64 seconds per version, 0.15.19 → 0.16.0 produced 319 → 317 input paints and 288 → 286 changes of the displayed range, with 321 → 319 total submissions. Software Vulkan used 2,881 → 2,692 CPU ms/s, 6,001 → 5,516 scheduled slices/s and 172 → 173 MiB RSS. These are replay checks on a virtual 60 Hz output. Multiple motion events may share a paint.

- In a separate validation run KWin advertised a scale of 180/120 and received 1350 × 900 buffers. Of 379 frames, 263 updated connector parameters and 190 handled input. No Vulkan validation errors appeared.
- A diagnostic link forced an acquisition timeout on attempt 96. The next attempt submitted successfully in 4 ms and 29 ms in two trials.
- The private Plasma check passed icon toggles, minimize and restore, close and reopen, advancing hidden history, menu actions and quit. On the physical desktop the automated restore check had timed out on both 0.15.19 and 0.15.20. No native Windows checks were run.
- Linux Clang Debug and Release passed 31/31 CTests each. The release `app.wayland-events` test also passed ten consecutive times, including concurrent capture and display readiness, a second reader, nested iteration and disconnect. One earlier Debug `linux.cpu-recorder` run timed out. The full rerun passed, followed by three consecutive passes of that test.
