# Live chart scrolling on physical KWin

**Decision, 2026-12-07. Ship retained Vulkan.** The four-offset compositor prototype cost 25.81% of one core across ProcGlass and KWin during live replay, compared with 25.03% for Vulkan. It displayed fewer distinct chart positions, increased median scrub latency by 5.64 ms and exceeded the two-level RGB tolerance at every tested off-grid pose on the physical display. The extra backend and raster storage do not earn their cost on this system.

## Matched workload

The two modes ran from one Clang Release probe built from ProcGlass 0.8.28. KWin 6.8.4 drove the RTX 3080 Ti and the physical 3840 × 2160 HDR output at 119.88 Hz. Both modes drew the same 1024 × 680 logical window at 2×, six charts, annotations, live values and hover content. Hardware replay published every 100 ms and workloads every four seconds. Each process warmed up in the tray for 30.5 seconds.

The prototype drew four offsets into a GPU image 64 physical pixels wider than the window and four times its height. KWin imported the image as a tiled ARGB8888 DMA-BUF. A Wayland subsurface behind the application cropped the chart pixels. The foreground Vulkan surface drew the exact-time ticks, labels, peaks, cursor, tooltip and chrome. Live sample publication refreshed the chart image. Changes in axes, zoom or view coverage could also refresh it. The client queued up to four predicted crops between updates and limited prediction to known sample coverage. A fence protected handoff to KWin and a released slot had to be ready for GPU reuse. Rendering the image, synchronization and drawing the foreground all contributed to these measurements.

Each run measured two seconds in the tray, five seconds following live, three seconds with a stationary pointer over a chart, two seconds pinned, 3.3 seconds alternating the cursor between CPU and RAM, 3.1 seconds with eight alternating Ctrl-wheel inputs and two seconds minimized. The pointer replay sent one move every 19 ms and the zoom replay sent one wheel input every 360 ms. A pipe delivered timestamped input to the probe's normal SDL event path. No physical input device or optical sensor was involved.

## CPU, memory and scheduling

Three untraced runs per renderer used alternating order. Entries are medians, in percent of one CPU core. Each combined figure is the median of the three paired process sums. KWin includes the rest of the physical desktop. The live combined ranges were 24.13–25.13% for Vulkan and 25.19–25.86% for the prototype.

| Mode | Vulkan client | KWin | Combined | Crop client | KWin | Combined |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Tray | 0.61 | 12.06 | 12.67 | 0.62 | 13.15 | 13.71 |
| Live | 7.71 | 17.42 | 25.03 | 7.97 | 17.72 | 25.81 |
| Hover | 8.83 | 17.42 | 24.81 | 8.53 | 17.84 | 25.74 |
| Pinned | 0.88 | 9.70 | 10.58 | 0.86 | 10.30 | 11.17 |
| Scrub | 5.18 | 15.54 | 20.68 | 6.01 | 15.31 | 21.05 |
| Zoom | 4.67 | 14.34 | 19.56 | 6.20 | 14.61 | 20.84 |
| Minimized | 0.66 | 12.61 | 13.20 | 0.66 | 11.40 | 12.06 |

Median live RSS was 170.7 MiB for the Vulkan client and 171.0 MiB for the crop client. KWin measured 1005.0 and 1003.1 MiB respectively. The prototype allocated two 45,957,120-byte raster slots at the measured size, a combined 87.7 MiB of GPU allocations outside ordinary RSS accounting. Live voluntary thread switches per second were 920 client and 1071 compositor for Vulkan, and 938 and 1070 for cropping. Minimized, they were 68 and 590 versus 66 and 510. The host disabled scheduler statistics and restricted perf events. Voluntary switches are a scheduling proxy. Exact wakeups and isolated compositor GPU time were unavailable.

## Presentation and interaction

One additional traced run per renderer recorded Wayland presentation feedback and client Vulkan timestamp queries. Each cell below gives presented / discarded counts. A child's feedback is timed independently of its parent's. Child discards lack a presentation timestamp and are attributed when the surrounding submitted IDs fall in the same interval.

| Mode | Vulkan window | Crop foreground | Crop child | Chart-image refreshes |
| --- | ---: | ---: | ---: | ---: |
| Tray | 0 / 0 | 0 / 0 | 0 / 0 | 0 |
| Live | 596 / 2 | 584 / 6 | 590 / 7 | 51 |
| Hover | 347 / 8 | 346 / 7 | 354 / 7 | 30 |
| Pinned | 1 / 0 | 1 / 0 | 0 / 0 | 0 |
| Scrub | 173 / 1 | 174 / 0 | 170 / 2 | 0 |
| Zoom | 184 / 3 | 174 / 0 | 150 / 1 | 141 |
| Minimized | 0 / 0 | 0 / 0 | 0 / 0 | 0 |

All 596 Vulkan live presentations had distinct time ranges. The child displayed 522 distinct crop positions in 590 presentations. Median / p95 live presentation spacing was 8.342 / 8.411 ms for Vulkan and 8.343 / 8.411 ms for the crop child. Each client received 50 hardware samples. All 548 Vulkan animation-only paints and all 540 crop foreground animation-only paints had zero ImGui layouts, history scans, chart tessellations and history-buffer uploads. Both clients collected 20 samples while minimized and submitted zero frames. While scrubbing a pin, the prototype could resubmit an identical crop as the foreground changed.

| Client GPU command time | Vulkan median / p95 | Crop median / p95 |
| --- | ---: | ---: |
| Live | 60 / 111 µs | 53 / 172 µs |
| Hover | 62 / 136 µs | 64 / 279 µs |
| Scrub | 71 / 153 µs | 58 / 133 µs |
| Zoom | 82 / 145 µs | 253 / 1144 µs |

| Software input to presentation | Matched inputs, Vulkan / crop | Vulkan median / p95 | Crop median / p95 |
| --- | ---: | ---: | ---: |
| Cursor update over pinned charts | 172 / 173 | 16.43 / 24.43 ms | 22.07 / 27.16 ms |
| First visible change of eased zoom | 8 / 8 | 27.02 / 30.39 ms | 30.58 / 33.38 ms |

The scrub analysis paired individual moves with one presented input paint before the next move. Zoom required the displayed duration to change. The crop child's first changed zoom pose agreed with its foreground's timestamp for all eight inputs. These intervals include software dispatch, rendering, queuing and compositor presentation up to the reported timestamp. Panel response and physical device latency were outside the measurement.

## Whole-window fidelity

KWin captured the probe window by its window ID, including the composed child. The reference rendered fresh Vulkan geometry for the exact same deterministic history, pointer, overlays, dimensions, zoom and elapsed time. The physical captures were 2048 × 1360 pixels. Counts below include every pixel whose RGB difference exceeded two levels in any channel.

| Time window | Physical on-grid control | Physical off-grid range, 8 / 17 / 42 / 83 ms |
| --- | ---: | ---: |
| 30 seconds | 1,770 | 65,660–75,064 |
| 17.347 seconds | 243 | 40,101–42,370 |

The [earlier in-renderer fixture](chart-rendering.md#four-offset-accuracy-at-arbitrary-zoom) gave the four-offset approach exact on-grid results. The actual compositor path also showed differences in its on-grid controls. On separate virtual KWin outputs the 30-second and 17.347-second controls exceeded tolerance at 72 and 16 pixels at 1×, and 538 and 100 pixels at 1.25×. Off-grid cases exceeded tolerance at both scales. Vulkan validation reported no errors in the virtual capture runs. The measured decision applies to the four-offset live compositor design on this software and hardware.
