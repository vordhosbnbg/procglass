# Intel HD Graphics 4600 counters on Linux

On 2026-12-28 we tested the integrated GPU in a Core i7-4790S (Haswell GT2, PCI ID `8086:0412`) for [R-012](../ROADMAP.md#r-012--establish-which-allocation-dram-and-gpu-tracks-are-defensible). **The most useful combination for continuous capture was per-engine busy time and graphics memory-controller traffic at 100 ms.** Both required performance-monitoring permission on this host. The desktop user could read clocks, sleep residency and per-client system memory.

The host ran Arch Linux with kernel 7.3.11-zen1-2-zen, i915, Mesa 26.3.3 and intel-gpu-tools 2.6. ProcGlass 0.18.46 (`linux-clang-release`) rendered through Intel HasVK on Plasma Wayland. The [Linux sampler](../../src/collect/linux/GpuSampler.cpp) found the PCI adapter but its usual utilization and VRAM files were absent. The two live graphs stayed empty. The measurements below used standalone probes with the display asleep. The [recorder follow-up](#recorder-follow-up) uses the same sources in ProcGlass.

For application draw times, see [Vulkan on Intel HD Graphics 4600](intel-vulkan.md). Its per-frame timestamps also show where the sampled engine counters miss brief activity.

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

### Where the tray CPU time went

The original 6.31 CPU ms/s difference between medians did not repeat. The largest repeatable increase during a parallel build was on the desktop threads handling tray messages. Another eight launches of the same two releases with the same timing gave medians of 29.05 and 29.44 ms/s while a parallel build varied in intensity. The earlier trials lacked per-thread profiles and host load measurements, so their exact difference cannot be attributed retrospectively.

To isolate the subscription, a temporary `linux-clang-release` build of the 0.18.51 desktop changed only the [initial `kernelGpu` option](../../src/app/main.cpp) between runs. Both settings kept BPF process and I/O sampling, all six Plasma tray graphs, the 100 ms period and the same Release collector. The control used local clock and RC6 readings. The test confirmed zero or six open performance descriptors and no Vulkan library in the desktop. With the display asleep and a parallel build occupying the eight logical CPUs, four adjacent pairs ran in both orders, twice each. Each measured 12 seconds after three seconds of warm-up.

| Thread | Local clock (CPU ms/s) | Helper events (CPU ms/s) | Mean change |
| --- | ---: | ---: | ---: |
| Collector | 5.08 | 5.71 | +0.63 |
| Desktop recorder | 18.61 | 18.16 | −0.45 |
| Desktop main | 2.28 | 2.53 | +0.24 |
| Desktop GDBus | 2.47 | 3.05 | +0.58 |
| Other desktop threads | 2.09 | 2.07 | −0.02 |
| **Combined** | **30.53** | **31.51** | **+0.98** |

The four paired increases ranged from 0.63 to 1.51 CPU ms/s. The mean is about 0.10% of one logical CPU. The table uses per-thread scheduler time, with each entry rounded independently. Per-thread performance counts including kernel execution rose from 44.45 to 44.74 million instructions/s and from 107.35 to 110.48 million cycles/s across both processes. The ratio of cycles to reference cycles was stable across these eight trials.

Separate temporary Release probes placed thread CPU clocks around the [helper](../../src/collect/linux/CollectorMain.cpp), [Intel sampler](../../src/collect/linux/IntelGpu.cpp), [recorder](../../src/collect/linux/CpuRecorder.cpp) and [Plasma tray](../../src/app/PlasmaTray.cpp). Each condition had three 12-second windows after warm-up. These estimates include timing overhead and variable build load. They explain the work inside each stage and should be kept separate from the paired totals.

- **GPU collection moved between processes.** With the GPU runtime active, the helper spent 0.84 CPU ms/s on the complete Intel sample. Checking device presence and runtime state took 0.34, clock and RC6 took 0.25, and all six performance reads together took 0.17, about 17 µs per group. The previous local Intel path took 0.48 CPU ms/s and stopped while the helper supplied readings.
- **The existing socket carried the extra data.** The helper received ten requests and sent ten replies per second in both modes. Sending went from 0.13 to 0.14 CPU ms/s and the recorder's receive step stayed near 0.19. Processing the Intel sample on receipt took 0.024 CPU ms/s. The independent DRM buffer scan averaged about 6.1 CPU ms/s in both modes under this load. It was expensive even without the subscription.
- **The tray threads used more CPU without a corresponding increase in icon updates.** The GPU icon signalled about 2.1 times/s in both modes. Plasma fetched its pixmap 2.3 versus 2.4 times/s. A third condition kept all six counters and suppressed only standalone GPU tooltip notifications. The GDBus thread still averaged 2.79 CPU ms/s compared with 2.85 normally and 2.48 for the local control. In four further launches with graph computation intact and all recurring icon and tooltip signals suppressed, GDBus used no measurable CPU and the main thread used 0.80–0.86 CPU ms/s across both settings. Build load varied, so this control isolates the role of tray messaging without establishing the cost of any one message.

There was also a **kernel timer effect**. A standalone probe opened each event set, read it once to verify access, then held it open without further reads for two seconds. It used the same 100 ms sleep loop with no counters. Across four interleaved windows per condition, median local timer interrupt rates on CPU 0 from `/proc/interrupts` were 1,021/s with no counters, 1,018/s with traffic and power only, 1,237/s with render busy alone and 1,279/s with all four busy events. Build load changed during the first control window. These system-wide counts on CPU 0 show that the engine subscription itself matters even between reads. They cannot be converted into process CPU time or idle wakeups. The [current subscription](../../src/collect/linux/IntelFeed.hpp) keeps the events open between samples, even at a slower read cadence.

### Idle i915 timer interrupts

On this HD 4600, **opening engine counters while the GPU was already idle started a 200 Hz timer**. The first graphics workload stopped the extra idle interrupts when it finished. Later workloads restarted sampling while active and stopped it again on idle. Opening another independent set of counters while idle could restart the problem.

We ran the 0.18.53 `linux-clang-release` tray and socket-activated helper on Linux 7.3.11-zen1-2-zen, with the display asleep and the main window unopened. Two runs opened six performance events, waited 14 seconds, ran three seconds of blitter copies and kept the events open for another 15 seconds. Temporary BPF probes counted `i915_sample` calls on all CPUs. One run traced graphics unit (GT) park and unpark transitions. The other matched calls to CPU 0 local timer interrupts and counted high-resolution timer expirations inside each interrupt.

| Full idle windows in the interrupt trace | Before the copies | After the copies |
| --- | ---: | ---: |
| Seconds observed | 13 | 14 |
| i915 timer callbacks, all CPUs | 2,600 | 0 |
| CPU 0 local timer interrupts containing i915 sampling | 2,600 | 0 |
| Of those, i915 was the only high-resolution timer to expire | 2,595 | 0 |

Both runs gave the same idle callback rates. The table excludes startup and the transition back to idle, when a final callback can still fire. Under load the timer could move to another CPU. The interrupt counts establish how often sampling ran, without measuring exact sleep exits or energy use.

In separate controls, holding just render busy or all four engine events produced the same 200 callbacks/s. Holding only graphics traffic and power produced none. At both 100 ms and 500 ms read intervals, the Release sampler saw the initial 200 Hz timer and then zero callbacks between two copy workloads. All six events remained readable. A live recorder switched twice from the default layout to GPU RAM alone. Each switch closed all six helper events, stopped the timer and preserved the two-second memory observations for three clients.

**What to change.** Keep one shared subscription for continuous engine coverage. Slowing reads leaves the timer unchanged. Closing between reads would miss work and could restart the timer on every subscription. To avoid the cost when engine readings are unnecessary, [remove the GPU activity row](../USER-GUIDE.md#choose-graphs-and-appearance) and keep GPU RAM.

The [matching i915 driver](https://raw.githubusercontent.com/zen-kernel/zen-kernel/v7.3.11-zen1/drivers/gpu/drm/i915/i915_pmu.c) starts the timer in `i915_pmu_enable()` even when every GT is parked. The callback then skips every GT and reschedules itself. The last park normally clears `timer_enabled`, but that transition already happened before the subscription. A candidate kernel fix guards the call to `__i915_pmu_maybe_start_timer(pmu)` in `i915_pmu_enable()` with `if (pmu->unparked)` under the existing lock. Keep the guard at that call site. The first unpark calls the same function **before** setting its bit.

The original and patched `i915_pmu.o` compiled with the matching Arch Linux Zen headers and GCC 16.2.1. A separate C harness exercised the extracted timer logic with simulated hardware and locks. Across 16,848 single transitions covering two GTs, repeated subscribers, frequency, engine and RC6 events, and software busy accounting, the guard removed 1,606 unnecessary starts and preserved all expected starts and stops. These are test cases, not observed frequencies. The patch was neither installed nor tested on a running kernel. A native retest should check idle subscription, first and repeated bursts, a second subscription while parked, and final release.

### Empty GPU batch at counter startup

**A single empty batch stopped the idle timer on the HD 4600, at the cost of waking the GPU.** We tested a temporary 0.18.53 `linux-clang-release` helper on the same kernel with the packaged service permissions. The helper submitted once after opening the shared engine events, before the first baseline. A second client reused the subscription. The shipping helper performs no GPU submission.

The prototype opened the integrated GPU's render node, allocated a 4 KiB GEM buffer and wrote eight bytes containing [`MI_BATCH_BUFFER_END`](https://raw.githubusercontent.com/zen-kernel/zen-kernel/v7.3.11-zen1/drivers/gpu/drm/i915/gt/intel_gpu_commands.h) and padding. It submitted the buffer to the copy engine with `I915_EXEC_BLT`, requested completion with a 5 ms `GEM_WAIT` timeout, then closed the descriptor. Opening the node or just writing the buffer did not unpark the GT. Waiting for completion could shorten the delay to parking, but the driver still chose when to park.

We launched the unopened Plasma Wayland tray once per helper with the display asleep and the device runtime-suspended. During the 14 seconds from launch to the first real copy workload, **CPU 0 local timer interrupts containing i915 sampling fell from 2,774 to 383**. The prototype had none in the last 11 seconds of that window. Both runs retained six events, captured the copy workload and had zero sampling callbacks for the next 14 full idle seconds. A second socket client read all six events in 130 consecutive samples per run. Background CPU load varied, so these counts cannot establish a system energy saving.

In 12 separate three-second subscriptions at 100 ms cadence, nine recorded just one callback and three recorded 247–248 before parking. All had zero in the final second. For the 11 starts with the device already runtime-active, median submission time including open, wait and close was 0.27 ms elapsed and 0.20 ms of thread CPU time. No copy busy time registered from the empty batch in these trials.

**Power and measurement trade-off.** In two starts from runtime suspend, submission took 2.06 and 2.52 ms. Even with the baseline taken after the wait, the first 100 ms reported 0.45 and 0.77 W and no RC6 sleep. In a 20-second run the GT parked after about 1.2 seconds while the PCI device remained runtime-active throughout. An unmodified sampler starting from suspend stayed suspended throughout a separate four-second control. Other GPU activity prevented isolating the effect of clock and residency reads on the return to suspend.

Under heavy CPU load, switching from GPU RAM alone back to full capture produced a helper timeout with both the original and experimental builds. Reconnecting opened another set of events and the prototype submitted again. This makes repeated wakeups possible during connection trouble.

The [driver fix](#idle-i915-timer-interrupts) avoids synthetic activity. If offered, a user-space workaround should be opt-in, limited to verified hardware and rate-limited across reconnects. A failed submission should leave recording available. Net energy and other Intel models remain unverified.

### Finding DRM clients

On this HD 4600, a temporary Clang `-O3` probe rotated five stopping points through 28 passes, discarding the first two per condition. A parallel build occupied the eight logical CPUs. Median thread CPU time per scan was 1.56 ms through opening accessible descriptor directories, 4.07 ms through listing descriptors, 12.28 ms through resolving links, 12.80 ms through reading fdinfo and 13.09 ms for the full scan. Of 3,534 descriptors across 92 accessible directories, only 18 links led to DRM devices, yielding three visible process totals. Most of the work went into finding the handles.

The 0.18.52 Release helper can [mark candidate processes](../BPF-COLLECTOR.md#drm-client-discovery) for a single request. Under compilation load, four groups of 50 CPU-only snapshots and four groups adding the search gave median helper scheduler time of 0.16 and 1.56 ms per request. This is the helper cost alone. Two ordinary socket clients verified opening, duplicating and closing a render descriptor, requests without hints, fallback above the 2,048-row bound and recovery on the next request.

### GPU RAM scan cost with the helper

ProcGlass 0.18.53 requests [candidate processes](../BPF-COLLECTOR.md#drm-client-discovery) on the existing workload socket when GPU RAM is due. Only the search changes. The desktop still resolves descriptors and reads current fdinfo for each candidate with normal user permissions. It caches no descriptor numbers, byte counts or process lists across scans.

On the same Haswell desktop, a temporary Release probe compared the two search paths in alternating order. Each pair issued one CPU-only snapshot followed by a full local scan and one snapshot with discovery followed by a targeted scan, reversing the order on the next pair. Each run discarded four warm-up pairs and measured 40 pairs with 110 ms between pairs. The figures below are median CPU milliseconds per sample, summing helper scheduler time for the request and desktop thread time for selecting PIDs and scanning. The samples exclude desktop socket handling. The full and targeted paths agreed on every PID, resident byte count and omission count in all 80 pairs.

| Workload | Full search | With helper discovery | Reduction |
| --- | ---: | ---: | ---: |
| During a five-way Debug build | 9.22 ms | 2.43 ms | 74% |
| After compilation | 20.18 ms | 4.65 ms | 77% |

The second run took more CPU time on both paths. CPU frequency and other host work were uncontrolled. Compare within each pair of conditions. The helper visited more files than an ordinary user could see and returned four candidate PIDs. The desktop found three accessible processes on this device. The benefit depends on how many descriptors those processes hold.

**Tray comparison.** Four pairs of cold Plasma Wayland launches compared the saved 0.18.51 desktop and 0.18.53 against the same 0.18.53 socket-activated helper. Two pairs ran in each order. The `linux-clang-release` builds used default 100 ms hardware and workload sampling, two-second memory scans, six tray graphs and six open Intel performance events. The display slept throughout. Neither desktop loaded Vulkan. Each observation covered seconds 3–15. Other background work continued.

| Mean per launch | Full search | With helper discovery |
| --- | ---: | ---: |
| Desktop CPU ms/s | 15.44 | 11.54 |
| Helper CPU ms/s | 3.63 | 4.55 |
| Combined CPU ms/s | 19.08 | 16.09 |
| Combined RSS at end | 29.95 MiB | 30.28 MiB |
| Combined voluntary switches/s | 100.2 | 102.3 |

Combined CPU fell in all four pairs, by 2.24–3.77 ms/s. The mean saving was **2.99 CPU ms/s (16%)**. Voluntary switches do not measure exact wakeups. These short trials cover the unopened tray only.

A live Vulkan process with duplicate render descriptors increased the chart from 377.07 to 505.79 MiB. Its 128.72 MiB entry appeared once and disappeared on exit. A memory-only layout still requested discovery every two seconds after startup. A CPU-only layout requested none. Clearing the candidate bits or dropping a reply restored the full scan for that observation. The delayed observation used its actual scan time, with unresolved owners during the process gap. The next valid reply restored the fast path. A 0.18.51 helper retained BPF workload capture and Intel engine data while the new desktop used full local scans. With no helper, ordinary four-second scans still found all three clients.
