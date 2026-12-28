# Intel HD Graphics 4600 counters on Linux

On 2026-12-28 we tested the integrated GPU in a Core i7-4790S (Haswell GT2, PCI ID `8086:0412`) for [R-012](../ROADMAP.md#r-012--establish-which-allocation-dram-and-gpu-tracks-are-defensible). **The most useful combination for continuous capture was per-engine busy time and graphics memory-controller traffic at 100 ms.** Both required performance-monitoring permission on this host. The desktop user could read clocks, sleep residency and per-client system memory.

The host ran Arch Linux with kernel 7.3.11-zen1-2-zen, i915, Mesa 26.3.3 and intel-gpu-tools 2.6. ProcGlass 0.18.46 (`linux-clang-release`) rendered through Intel HasVK on Plasma Wayland. The [Linux sampler](../../src/collect/linux/GpuSampler.cpp) found the PCI adapter but its usual utilization and VRAM files were absent. The two live graphs stayed empty. The measurements below used standalone probes with the display asleep. The [recorder follow-up](#recorder-follow-up) uses the same sources in ProcGlass.

## Ordinary user

- **Frequency and sleep.** Under `/sys/class/drm/card1/gt/gt0`, `rps_act_freq_mhz` reached 1,200 MHz under sustained load and read zero in deep sleep. `rps_cur_freq_mhz` could still show 1,100 MHz at idle. `rc6_residency_ms` measured time asleep. With a 32 ms pause after each Vulkan copy, the GPU spent 30.6% of the interval outside RC6 while the render engine was only 12.8% busy. Keep sleep and utilization separate.
- **Client buffers.** [DRM fdinfo](https://docs.kernel.org/gpu/drm-usage-stats.html) exposed total, resident, active, shared and purgeable bytes in system memory. After allocating and touching two 64 MiB buffers, the Vulkan client's total rose from 1.04 to 129.04 MiB and residency from 0.08 to 128.09 MiB. Duplicating the descriptors made a naive sum report 258.07 MiB. Count each PCI device and DRM client ID once. Buffers can still be shared across clients, and access to other processes can be incomplete.
- **Limits.** No client reported engine time. [i915 stops after memory accounting on graphics generations below 8](https://raw.githubusercontent.com/torvalds/linux/master/drivers/gpu/drm/i915/i915_drm_client.c). The i915 memory-region query returned only system memory. Label accessible resident bytes as GPU buffers in system RAM. The 1.5 GiB [Vulkan heap budget](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceMemoryBudgetPropertiesEXT.html) applies to the calling process. Neither supplies dedicated VRAM usage. There was no separate GPU temperature sensor in hwmon or the thermal zones.

## Device counters with performance permission

With `perf_event_paranoid=2` and `dev.i915.perf_stream_paranoid=1`, both system-wide performance events and the i915 profiler returned permission denied. Granting only `CAP_PERFMON` to the individual measuring processes worked. The workloads ran as the desktop user. No sysctls, installed file capabilities or driver settings were changed.

The table shows steady intervals from the first of two runs without the hardware profiler. The probe divided counter deltas by measured monotonic time. The arithmetic shader ran 512 pairs of vector fused multiply-add operations in each of 65,536 invocations per dispatch. The streaming shader copied 64 MiB per dispatch. FFmpeg decoded a looping 1080p H.264 test pattern through a locally staged i965 VA-API driver. A CPU-only copy exercised the same memory controller.

| Workload | Render / compute busy | Video busy | Graphics requests, GiB/s | All DRAM reads + writes, GiB/s | GPU power, W |
| --- | ---: | ---: | ---: | ---: | ---: |
| Idle | 0% | 0% | 0.00 | 0.03 | 0.00 |
| Vulkan arithmetic | 98.75% | 0% | 0.19 | 0.23 | 17.68 |
| Vulkan copy | 99.50% | 0% | 18.38 | 18.47 | 17.53 |
| Video decode | 0% | 100% | 3.05 | 7.99 | 14.44 |
| CPU copy | 0% | 0% | 0.00 | 19.65 | 0.00 |

Each row covers 20 consecutive 100 ms intervals after warm-up, except the CPU control with 15. [i915 PMU](https://raw.githubusercontent.com/torvalds/linux/master/drivers/gpu/drm/i915/i915_pmu.c) busy readings on this generation are sampled estimates. We sampled the busy counters for `rcs0` (render and compute), `bcs0` (copy), `vcs0` (video) and `vecs0` (video enhancement). A separate 16 MiB blit loop drove the copy engine to 95.3% and preserved the marker at the end of the buffer. VA-API motion-adaptive deinterlacing drove video enhancement to 100% alongside 9.7% decode. Keep engines separate because they overlap. The average readings for active engines agreed with `intel_gpu_top -p -c -s 100` within 1.1 percentage points across arithmetic, streaming, blit and deinterlacing checks. Both readers use the same kernel counters.

The [memory controller's GT request counter](https://raw.githubusercontent.com/torvalds/linux/master/arch/x86/events/intel/uncore_snb.c) (`uncore_imc/gt_requests/`) counted 64 bytes per event on this machine. In the two Vulkan copy runs, it measured 18.38 and 15.45 GiB/s against 18.14 and 15.83 GiB/s of submitted reads plus writes over the full phases. Caches, other traffic and different observation windows affect this comparison. Keep this aggregate distinct from separate read and write counts or per-process bandwidth. [RAPL GPU energy](https://raw.githubusercontent.com/torvalds/linux/master/arch/x86/events/rapl.c) (`power/energy-gpu/`) divided by elapsed time gives average GPU-domain power. A reported zero is subject to counter resolution.

## Detailed profiling and cost

One additional run used the [i915 observation architecture](https://docs.kernel.org/gpu/i915.html) with the existing `RenderBasic` set. Intel's decoder returned 9,509 reports over about 25 seconds, normally 2.62 ms apart. We mapped GPU ticks to monotonic time using 51 timestamp correlations and time-weighted consecutive report pairs inside the workload phases.

| Workload | Execution units active | Execution units stalled | GT interface reads / writes, GiB/s |
| --- | ---: | ---: | ---: |
| Vulkan arithmetic | 93.7% | 3.8% | 0.19 / 0.19 |
| Vulkan copy | 7.4% | 91.2% | 8.42 / 8.40 |

These counters separate compute from stalls even when both saturate the render engine. They measure a different interface from the memory controller. During decode, the profiler reported 4.66 GiB/s read and 5.22 GiB/s written while the controller attributed 2.97 GiB/s to graphics. The profiler's GPU busy field also read zero during saturated video decode.

**Keep detailed profiling opt-in.** In three alternating four-second idle pairs, performance counters alone allowed nearly 100% RC6 residency. Opening the profiler held the GPU at 200 MHz with 0% RC6 and raised reported GPU power from 0.00 W to 1.12–1.14 W. Each comparison used 25 middle samples. This also shows why time outside RC6 cannot substitute for engine activity.

**Validate each signal independently.** All 810 scheduled 100 ms PMU reads across the three workload runs returned counts without multiplexing. In both runs without profiling, the RC6 counter jumped by more than the elapsed time in the interval containing Vulkan startup (208% and 117% of a tick). Keep such intervals as gaps and re-establish the baseline. Even ordinary sysfs RC6 deltas occasionally exceeded elapsed time by about 1% at 100 ms.

Median elapsed time to read 18 open event descriptors was 21–28 µs per tick across runs, excluding kernel sampling, setup, client scans and presentation. A full desktop and tray cost comparison, process churn, device loss, suspend, other Intel generations and the Xe driver remain untested. R-012 stays open.

## Recorder follow-up

ProcGlass 0.18.47 adds an [i915 reader](../../src/collect/linux/IntelGpu.cpp) for the single-GT integrated adapter at `0000:00:02.0`. It discovers the DRM card under that PCI device, reads the actual MHz and RC6 counters while runtime-active, and opens supported system-wide events with the existing process permissions. It reads event IDs, CPU bindings, units and scale factors from sysfs. It skips ambiguous CPU bindings and drops multiplexed, reset or invalid intervals. Removing GPU tracking closes the events. The collector leaves the detailed profiler closed.

On the same HD 4600, two simultaneous 13-second Linux Clang Debug recorder runs exercised Vulkan arithmetic, streaming copies, dedicated blits and VA-API deinterlacing. The ordinary account recorded 119 of 130 clock intervals and 112 sleep intervals, including a peak of 1,200 MHz. Runtime suspend and invalid residency deltas left gaps. With process-local `CAP_PERFMON`, render, copy, video, graphics traffic and GPU power covered 130 intervals each. Enhancement covered 129. Neither run changed system permissions. The same collector feeds owned tray and desktop snapshots.

## Integrated memory and desktop checks

ProcGlass 0.18.49 adds a [bounded fdinfo scan](../../src/collect/linux/IntelMemory.cpp) for accessible DRM clients. Per scan it visits at most 4,096 PIDs and 32,768 descriptors, retains 2,048 matching records and reads up to 4 KiB per fdinfo file. It filters on i915 and the adapter PCI address, takes resident system bytes once per client ID, and combines clients belonging to each PID. A descriptor shared across PIDs stays unattributed. The result always has partial client coverage. No usable readings leave a gap. A valid zero remains zero.

The standalone optimized reader detected the test process growing from 81,920 to 134,316,032 resident bytes with duplicate render descriptors open. A standalone Clang `-O3` run of that scan over 27 observations with the Vulkan fixture present took a median 5.85 ms of elapsed time (5.51–12.08 ms). The recorder uses the existing two- or four-second GPU memory deadline. At the four-second cadence, reading clients after the process scan left every observation unresolved. Reading them before the coincident process scan allowed stable identities to resolve after warm-up at both cadences.

Four short Linux Clang Release runs tested 0.18.46, 0.18.49 twice and 0.18.46 again. Measurements covered seconds 2–14 in the cold Plasma tray with all six charts, `--workloads`, the ordinary user, a 100 ms hardware period and the display asleep. Before the changes, thread scheduler counters gave 6.93–8.58 CPU ms/s, 57.5–63.5 voluntary switches/s and 15.05–15.22 MiB RSS. With the new sources the ranges were 8.10–10.88 CPU ms/s, 64.8–65.3 voluntary switches/s and 16.54–16.64 MiB RSS. No run loaded Vulkan. The display slept during this check, so the clock and RC6 paths could skip reads. These short trials do not establish active-display cost, exact wakeups or the full R-005 comparison.

## Socket-activated helper

ProcGlass 0.18.51 on the same HD 4600 used the [Intel snapshot extension](../BPF-COLLECTOR.md#integrated-intel-gpu-events) with the normal desktop user. The desktop had no effective capabilities. A temporary systemd socket with access limited to the testing UID activated the Release helper under the packaged dynamic user, capability and sandbox settings. The helper used its existing `CAP_PERFMON`. No additional BPF programs, desktop privileges or changes to kernel settings were needed.

Two simultaneous Release recorders ran for 14 seconds during Vulkan arithmetic and streaming copies, dedicated blits and VA-API deinterlacing. At a median interval of 100 ms all six events covered 138 intervals (13,735 ms). At 500 ms all six covered 27 intervals (13,335 ms). Startup, the initial baseline and the last pending request fall outside those measured windows. The fast recorder saw render, copy and enhancement each reach 100%, video reach 25%, graphics traffic reach 17.3 GiB/s and power reach 19.58 W. These peaks occurred at different times. The desktop displayed Engine max, clock, traffic and power on Intel HasVK under virtual KWin. On the physical Plasma session the tray tooltip reported 100% render, 1,200 MHz, 15.1 GiB/s and 17.29 W during streaming. The unopened tray did not load Vulkan.

Two socket clients shared six event descriptors. Dropping one client kept the six open. Removing the last subscription or closing the last interested socket left zero. Stopping the service during live capture restored local readings and left an engine gap from 2.001 to 3.381 s. Socket reactivation started a fresh baseline. A separate layout change stopped sampling while the GPU row was absent. The 0.18.49 helper rejected the extension and the new recorder retained 100 ms BPF workload capture with the clock chart. The existing device I/O probe still matched 37,236 loopback bytes and 65,536 bytes on the partition and whole disk in each direction.

### Short tray cost check

Eight cold Release launches on Plasma Wayland compared the 0.18.49 and 0.18.51 desktops against the same 0.18.51 helper, with the display asleep, default 100 ms hardware and workload sampling and all six tray graphs. The first four ran old, new, new, old and the next four reversed that order. Each measurement covered seconds 2–12. The test checked zero or six performance descriptors respectively and confirmed that neither desktop loaded Vulkan.

Combined desktop and helper CPU time from thread scheduler counters was 21.92–30.48 ms/s before and 29.11–41.87 ms/s after. The medians were 25.28 and 31.59 ms/s, respectively. Combined RSS was 29.48–30.03 MiB before and 29.25–29.90 MiB after. Voluntary context switches were 90.6–102.0/s before and 92.2–105.9/s after. These short trials varied between runs. They include other monitoring work and omit kernel work charged to other contexts. They do not isolate event read cost, measure exact wakeups or cover the full R-005 workloads.
