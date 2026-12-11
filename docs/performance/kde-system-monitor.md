# ProcGlass and KDE System Monitor on Plasma

ProcGlass 0.13.4 used 13.03% of one logical CPU with its six-graph overview following live. KDE System Monitor 6.8.4 used 7.21% on Overview and 4.38% on History. These figures include each monitor's collector. ProcGlass also coincided with more CPU work in KWin while it repainted the live window at 120 Hz.

In the tray, ProcGlass and its helper used 5.24% of one CPU compared with 6.68% for KDE System Monitor minimized. Plasma and KWin together used 4.70% with the six ProcGlass tray graphs, compared with 2.20% with KDE minimized. The sum across those four processes was 9.93% for ProcGlass in the tray and 8.88% for KDE minimized.

## CPU and framebuffer memory

CPU values are the mean of two 14-second runs. A value of 100% corresponds to one logical CPU. The framebuffer column covers the monitor process only and uses the NVIDIA driver's reported per-process allocation.

| View | Monitor CPU | Collector CPU | Monitor + collector CPU | KWin CPU | Plasma CPU | Monitor framebuffer |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Desktop without either monitor | — | — | — | 1.80% | 0.32% | — |
| ProcGlass following live | 11.33% | 1.70% | 13.03% | 13.44% | 2.91% | 41 MiB |
| ProcGlass closed to tray | 3.54% | 1.70% | 5.24% | 2.69% | 2.01% | No process entry |
| KDE Overview | 6.59% | 0.62% | 7.21% | 2.78% | 0.36% | 91 MiB |
| KDE History | 3.98% | 0.40% | 4.38% | 4.16% | 0.34% | 93 MiB |
| KDE Overview minimized | 6.11% | 0.58% | 6.68% | 1.83% | 0.36% | 91 MiB |

KDE History varied from 3.63% to 5.13% including its collector. KWin varied from 2.97% to 5.35% during those two runs. ProcGlass's live readings including the BPF helper were 13.02% and 13.05%.

## GPU telemetry

| View | Median whole-device busy time per run | Median graphics clock per run |
| --- | --- | --- |
| Desktop without either monitor | 31–36% | 300–315 MHz |
| ProcGlass following live | 25–35% | 480–495 MHz |
| ProcGlass closed to tray | 22–37% | 330–345 MHz |
| KDE Overview | 21–28% | 420 MHz |
| KDE History | 13–21% | 435 MHz |
| KDE Overview minimized | 38% | 300–315 MHz |

Whole-device utilization includes the compositor and other graphics clients, and the GPU adjusted clocks across runs. NVIDIA returned numeric per-process SM utilization in 10 of 28 observations for live ProcGlass, two for KDE Overview, and nine for KDE History. The coverage was too sparse and uneven to use those samples to estimate each app's GPU time. Framebuffer allocation was stable across the corresponding runs. [NVIDIA process monitoring](https://docs.nvidia.com/deploy/nvidia-smi/)

## App GPU traces

A separate NVIDIA Nsight Graphics 2026.4.1 trace of each overview recorded the GPU time ranges for the app's draws, clears, and copies. Each app used its native backend and the same window dimensions as the CPU runs. The GPU clock was uncontrolled. The table counts overlapping action ranges once and divides their covered time by the trace duration. [Nsight Graphics GPU Trace](https://docs.nvidia.com/nsight-graphics/UserGuide/gpu-trace-ui.html)

| Overview | Trace | Presented frames | Median action time per frame | App action time per second | While the app's GPU context was scheduled |
| --- | ---: | ---: | ---: | ---: | ---: |
| ProcGlass, Vulkan | 3.59 s | 431 | 0.18 ms | 22.8 ms/s | 22.8 ms/s |
| KDE, OpenGL ES | 3.87 s | 22 | 4.08 ms | 25.4 ms/s | 16.2 ms/s |

ProcGlass drew about 120 frames per second in its trace. KDE drew about six, with updates in short bursts. The two apps' timed GPU actions covered similar time per second before accounting for scheduling. Restricting the ranges to when the app's GPU context was scheduled changes the ranking. Each result comes from one short trace, and the profiler dropped some periodic counter samples. The table uses timestamped actions and context ranges, excluding the periodic counters. KWin's composition is outside these app action measurements.

## Setup

Measured on 2026-12-11 on Arch Linux with a Core i7-5820K, RTX 3080 Ti, NVIDIA driver 620.85.02, and Plasma/KWin 6.8.4 on Wayland. The physical display ran at 3840 × 2160, 119.88 Hz, 2× scale, with HDR enabled. A temporary virtual desktop hid unrelated windows. Background desktop applications continued to run. The two monitors ran one at a time at the same 1200 × 820 logical window size.

ProcGlass used the Clang Release build, six tray graphs, the default 100 ms hardware interval, and 100 ms workload capture through the existing 0.12.17 manual BPF helper. Live animations were enabled. A separate capture trace verified the workload source and a median presentation interval of 8.342 ms. The CPU timing runs disabled tracing and Vulkan validation. KDE used the stock Overview and History pages at their own refresh cadence. Its CPU total includes `ksystemstats`. [KDE System Monitor architecture](https://github.com/KDE/plasma-systemmonitor)

The tests reversed the order of the ProcGlass and KDE Overview runs on the second pass. KDE History ran twice after those pairs. Both monitors settled for eight seconds before measuring their visible state. The tray and minimized measurements started five seconds after hiding the window. CPU timing used Linux process CPU clocks. NVIDIA process and device counters were sampled once per second during the runs. Raw logs are under `build/desktop-comparison/`.
