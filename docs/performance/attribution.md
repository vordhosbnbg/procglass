# Attribution source comparison

## Windows process source

Measured on 2026-12-11 on Windows 11 x64 with 12 logical CPUs and Clang 23.1.4 Release, using the limited query and synchronization process reader from 0.13.16. Two runs at each cadence alternated from fastest to slowest and back. The probe warmed the scan three times, then observed each cadence for 12 seconds on a normally active desktop. About 95–99 of 195–199 processes were observed without elevation.

| Scan cadence | Samples per run | Process CPU ms/s, two runs | Median scan wall time | p95 scan wall time |
| --- | ---: | ---: | ---: | ---: |
| 100 ms | 120 | 0.00, 7.81 | 1.30–1.35 ms | 1.44–1.48 ms |
| 500 ms | 24 | 0.00, 0.00 | 1.39–1.43 ms | 1.57–1.61 ms |
| 1 s | 12 | 1.30, 0.00 | 1.30–1.34 ms | 1.54–3.37 ms |

Process CPU comes from the kernel's process timing counters. The short windows quantize small readings, and CPU consumed outside the probe is excluded. Zero in the table is a below-resolution reading. Scan wall time is independently measured across each enumeration. The resident recorder starts at 500 ms to reduce the number of process scans fivefold from 100 ms while still observing work twice as often as 1 s. The probe excludes the cost of hardware collection, history publication and visible rendering. Process lifetimes contained between scan times can be missed.

Build with `cmake --build --preset windows-clang-headless-release --target procglass_windows_process_probe`. Run `build/windows-clang-headless-release/procglass_windows_process_probe.exe 500` for one run.

## Linux process and service sources

Measured 2026-12-07 on the [CPU baseline host](cpu-baseline.md) with the 0.3.1 Release probe, outside the desktop process. Both readers ran as the logged-in user. Each made ten observations at one-second intervals. Three rounds alternated the order of the readers. The first observation warmed the reusable storage. Each timing window covered 8.15 seconds and eight further scans. These are source costs before retention, grouping and rendering.

| Source | Entries per scan | Process CPU ms/s, three runs | Median scan wall time | Median end RSS | Median unavailable I/O readings |
| --- | ---: | --- | ---: | ---: | ---: |
| Process directories, including identity and invocation metadata | 410–411 | 18.43, 12.63, 17.57 | 16.33 ms | 4.52 MiB | 248 |
| Cgroup v2 hierarchy, CPU and one selected disk | 109 | 5.82, 3.82, 4.47 | 5.17 ms | 4.40 MiB | 108 |

Build the probe with `cmake --build --preset linux-clang-release --target procglass_attribution_probe`. Run the resulting `procglass_attribution_probe process` and `procglass_attribution_probe cgroup` separately. The six output fields are sample number, observed entries, scan wall microseconds, missed entries, capacity omissions and unavailable I/O readings. Use `tools/measureBaseline.py --pid "$probePid" --seconds 8.15` after the first sample. The probe uses the same disk selection as the hardware recorder.

The process reader retained the kernel name, accessible executable link, NUL-separated command line, parent PID, session, process group, controlling terminal, unified cgroup path and CPU start time. It read task CPU ticks, resident pages and the storage byte counters where accessible. A process could disappear during a scan. The default probe captured a maximum of 2,048 process records, 384 bytes of arguments and 512 bytes of executable path per process. A clipped argument or executable is marked. Stable workloads reuse scratch and record storage.

The cgroup reader opened at most 1,024 nodes and retained the directory inode, parent inode and path. Each CPU value includes descendants. Each disk value refers to the selected major and minor device. The root exported disk statistics on this host. Its subtree had CPU, memory and PID controllers enabled, so the 108 descendant groups had no `io.stat`. Missing device attribution must remain visible alongside the hardware totals. Task storage counters span devices and include I/O inherited from waited-for children. [Linux cgroup v2 counters](https://docs.kernel.org/admin-guide/cgroup-v2.html) · [Task storage accounting](https://man7.org/linux/man-pages/man5/proc_pid_io.5.html)

In a fresh user scope, three workers each consumed 90 ms of CPU and exited within 128 ms wall time. Neither endpoint process list contained any of their PIDs. The scope's inclusive CPU counter advanced 346,286 µs, including its launcher. The scope preserved evidence of the burst after all three workers exited. Its total alone could not supply their invocation identities.

## Resident capture

ProcGlass 0.3.3 enables workload capture with `--workloads`. The two readers share the existing timer. Hardware still samples once a second. Workload scans run every four seconds and use the midpoint of the scan for their capture time. Idle wakeups between scans prepare no workload buffers. The archive retains five minutes, at most 76 frames, 3,072 observations per frame and 6,144 distinct metadata versions. It reports omitted observations when a limit is reached. The tray reads hardware history. An open window copies the workload archive on a new revision and owns its copy while inspecting it.

The table covers three alternating cold-tray runs per mode on the baseline host. Each idle window lasted 12 seconds after a 4.5-second warm-up. It was followed by the same clean, eight-way build used for the hardware baseline. The table gives medians, with individual idle CPU measurements in parentheses. Tracing was disabled and the Vulkan loader was absent before the first open. Build CPU measures the monitoring process during the build.

| Tray mode | Idle CPU ms/s | Idle RSS | Idle voluntary switches/s | Build CPU ms/s | Build RSS |
| --- | ---: | ---: | ---: | ---: | ---: |
| Hardware | 1.00 (1.01, 0.74, 1.00) | 9.77 MiB | 6.00 | 0.75 | 9.77 MiB |
| Hardware and workloads | 7.96 (8.64, 5.54, 7.96) | 10.57 MiB | 6.00 | 4.43 | 10.68 MiB |

The workload scans added 6.96 CPU ms/s to the median idle result and 0.80 MiB to early RSS. After 304.5 seconds of unopened workload capture, a separate 12-second measurement used 13.72 MiB RSS, 7.30 CPU ms/s and six voluntary switches/s with the full retention window. Workload capture stays opt-in to preserve the default 2 CPU ms/s tray budget. Process churn and permissions affect scan cost and coverage. Timing on this workstation includes other desktop activity.

In a pseudo-terminal, one shell launched two simultaneous `cmake --build` processes and a standalone Clang invocation. Each Ninja runner started the same unfamiliar CPU worker in its own process group. A transient user service ran concurrently. A reader first requested the archive after both builds exited. Five scans remained at 17 seconds. Each worker had measured CPU and retained its own CMake PID through its Ninja parent. The independent compiler and the user service retained separate identities. A worker creating another process group inside an observed job keeps that job's ancestry. Workers missed entirely between scans can appear only in aggregate counters.

## Experiment with workload scans every 100 ms

Measured 2026-12-08 on the [CPU baseline host](cpu-baseline.md) with ProcGlass 0.10.0 and Clang 23.1.5 Release. A separate experimental build changed no-argument startup to enable workload capture, set its existing scan cadence to 100 ms, and raised the archive frame limit from 76 to 3,001 to preserve five minutes of retention. All three modes used 100 ms hardware sampling and the existing process, cgroup and GPU attribution paths.

The private KWin 6.8.4 Wayland session ran at 1440 × 900 and 119.85 Hz. With the window open, the same six hardware charts followed a 30-second viewport in a 1200 × 820 window with one labeled peak and a stationary pointer. Two runs per mode used fresh processes in the order hardware-only, four-second capture, 100 ms capture, then the reverse. Each run measured 12 seconds in the unopened tray, the duration of a clean eight-job build of `procglass_core` and `procglass_linux` in the tray, 12 seconds in the warmed live window, and four seconds after closing back to the tray. CPU timings used the process CPU clock with tracing disabled. Voluntary context switches are a proxy for wakeups.

| ProcGlass CPU, one core = 100% | Hardware only | Workloads every 4 s | Workloads every 100 ms |
| --- | ---: | ---: | ---: |
| Tray before first open | 1.20% | 2.03% | 30.91% |
| Tray during an eight-job build | 0.89% | 1.34% | 23.91% |
| Live overview at 119.85 Hz | 7.40% | 7.64% | 34.92% |
| Tray after closing the overview | 1.23% | 2.02% | 33.51% |

Values are medians of two observations. At 100 ms, cold-tray runs used 30.61% and 31.21% of a core. Live-window runs used 33.91% and 35.93%. Cold-tray voluntary context switches stayed near 60/s in all three modes. Main-thread CPU was about 5% of a core with the live window open in all three modes. The collector accounts for nearly all the increase.

Clean build times were 11.91–11.95 seconds with hardware-only monitoring, 10.76–11.92 seconds with four-second capture, and 12.79–13.20 seconds with 100 ms capture. These are two observations per mode.

The shorter 100 ms runs ended the unopened tray measurement at 54.3 MiB median RSS. The hardware-only and four-second modes measured 44.6 and 46.2 MiB. A separate 100 ms run warmed for 302 seconds before measuring mature retention. At the end of the unopened tray interval it used **159.9 MiB RSS and 36.46% of one core**. It used **392.3 MiB and 43.79%** in the live window, then **249.1 MiB and 37.17%** after closing. The window publishes its own workload history copy for inspection and retains it after closing. RSS includes shared mappings and varies with the graphics driver. Mature retention figures are from one run.

A separate instrumented run observed about 430 processes and 132 cgroups per scan. Each tray scan used 23.2 ms of collector CPU on average and had a 31.2 ms p95 wall time. While the window was open, scan CPU averaged 31.8 ms and p95 wall time was 38.3 ms. Grouping and history append added 0.22–0.31 ms per scan. Publishing the workload archive to the window averaged 0.42 ms per update. The instrumented run recorded 120 consecutive workload scans in each 12-second tray and live interval, with no missed deadlines. The live interval submitted 1,439 frames, received 1,438 presentation confirmations and zero discards, and had 8.34 ms median presentation spacing. The remaining submission fell within 2.85 ms of the end of the interval. Closing the window stopped rendering while scans continued. The timed CPU comparison above uses separate uninstrumented runs.

### Scan phases and slower invocation metadata

The follow-up used the same 0.10.0 Clang Release experiment at 100 ms in the unopened tray. A separate diagnostic binary traced the collector thread with `CLOCK_THREAD_CPUTIME_ID`, so the phase totals include kernel CPU consumed by file and driver calls. Discovery includes directory enumeration, identity lookups and descriptor lifetime. The process `stat` read supplies CPU ticks, RSS, lifetime identity, command name and ancestry in one read. Executable path and arguments come from `readlinkat` on `exe` and the `cmdline` file. Scan phase totals exclude later attribution and publication.

| Phase | Full scan, ms CPU/scan | Invocation cache, ms CPU/scan |
| --- | ---: | ---: |
| Process discovery and directory lifetime | 3.26 | 2.90 |
| Cgroup hierarchy discovery | 4.10 | 3.77 |
| Process CPU, RSS and identity via `stat` | 6.83 | 5.94 |
| Process I/O counters | 2.98 | 2.61 |
| Cgroup CPU counters | 2.03 | 1.87 |
| Cgroup I/O counters | 0.53 | 0.48 |
| NVIDIA GPU client telemetry | 5.59 | 6.57 |
| Process cgroup membership | 4.69 | 4.10 |
| Executable and command-line metadata | 5.44 | 1.11 |
| Cache maintenance and setup | 0.01 | 0.02 |
| Total | **35.44** | **29.38** |

The full diagnostic scan spent 7.36 ms on discovery, 17.95 ms on counter reads and the identity fields bundled with `stat`, and 10.13 ms on cgroup membership and invocation metadata. Values are means of 120 full scans and 119 cached scans, each seeing a median of 433 processes and 132 cgroups. A median of 271 processes had unavailable I/O counters. The timings include an estimated 1.6 ms of clock-reading overhead per scan. In both traces, p95 spacing between scan completions was 105.8 ms, and the longest interval was under 120 ms.

The prototype kept process and cgroup discovery, counter reads and process cgroup membership at 100 ms. It refreshed executable and command-line metadata every second with staggered expiry and refreshed immediately on first sight, a changed start time or a changed kernel command name. A fixture verified immediate counter and membership changes, expiry, command-name changes, PID reuse and cache removal when a task disappears. Changes to the executable or arguments within the same lifetime and command name become visible at the next metadata refresh, roughly a second later in the worst case at the observed cadence.

Three uninstrumented 12-second tray measurements per mode gave 36.72%, 36.90% and 37.29% of one core with the full scan, and 23.19%, 32.78% and 34.65% with the cache. The medians fell from **36.90% to 32.78% of one core**. This experiment measured live workloads and the individual runs varied. The phase trace isolated a reduction of 4.32 ms per scan in invocation metadata while maintaining the same counter cadence. Slowing PID enumeration would delay the first observation of new processes and could miss processes that finish between enumerations. Slowing cgroup membership reads can assign work to a previous service after a move.

### Filesystem calls and parser cost

A follow-up on 2026-12-08 linked the actual `ProcessScan` and `CgroupScan` from ProcGlass 0.10.0 Clang Release into a headless probe. It used the same primary disk selection and read every 100 ms on the baseline host. Three warmed 40-scan runs saw about 302 processes and 99 cgroups. The two readers together used a median **19.37 ms of CPU per scan** (range 15.53–20.12 ms). The kernel accounted for a median **70.3%** of their CPU time. The measured intervals recorded zero input block operations. This scope ends at the Linux filesystem readers. The earlier desktop measurements include NVIDIA client telemetry and use a desktop with more tasks and cgroups.

An independent 80-scan phase trace on the same host measured 4.34 ms of CPU for discovery, 8.23 ms for counter reads including fields bundled with `stat`, 3.56 ms for process cgroup membership and 3.74 ms for executable paths and command lines. Phase averages include about 0.96 ms of clock-reading overhead per whole scan. A separate 80-scan `perf stat` run measured a **1.12% user-space branch miss rate**. The host allowed user-space PMU counts. Kernel branch and cache miss counts were unavailable under the active perf permissions.

Four separate strace scans measured call counts and returned bytes. They averaged **6,133 filesystem calls per scan** for **98.5 KiB** of counter and metadata text, including executable links. Directory enumeration returned another **180.1 KiB** of directory entries. Per-process membership alone returned 8.8 KiB and made 1,212 calls per scan. Each successful membership read opened the file, read its text, read EOF and closed it. Across all text files, 1,064 of the 1,939 read calls per scan returned EOF.

| Filesystem operation | Calls per scan |
| --- | ---: |
| Open paths, including 332 failed opens | 1,813 |
| Read file contents | 1,939 |
| Close files and directories | 1,481 |
| Read executable links | 303 |
| Get directory entries | 200 |
| File metadata and descriptor control | 397 |

The Linux virtual files expose live kernel state. For example, the `stat` reader gathers task and thread-group data and formats a text record. The membership reader resolves a task’s cgroup and formats its namespace-relative path. This work repeats for each process, regardless of record size. [Linux procfs documentation](https://docs.kernel.org/filesystems/proc.html) · [Task stat implementation](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux.git/+/master/fs/proc/array.c) · [Membership implementation](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/333a396d71ce4083da31ccbf30772bf2da1509b4/kernel/cgroup/cgroup.c)

An isolated comparison reused the same enumerated set of 302 task and 99 cgroup directories. It covered process `stat`, `io`, and `cgroup`, plus cgroup `cpu.stat` and `io.stat`. Each pass attempted 1,104 files and decoded 771 records. Unreadable files kept their existing failure path. The probe rotated the order for four rounds and reported median CPU per pass. It retained directories for all live variants, so these numbers measure file access and parsing within the fixed set.

| File access for the fixed set | CPU per pass |
| --- | ---: |
| Open, read through EOF, decode, close | 3.17 ms |
| Keep file descriptors, positional read through EOF, decode | 1.75 ms |
| Keep file descriptors, take one positional read, decode | 1.42 ms |
| Replay 85.3 KiB of captured records through the same decoders in memory | 0.14 ms |

For membership alone, the matching figures were 0.95, 0.40, 0.28 and 0.003 ms. Retaining descriptors reduced work even with identical EOF checks. The one-read arm decoded the same number of records on this corpus. Its result applies to these short records under the probe conditions. A live descriptor cache would also have to handle exits, PID reuse, cgroup removal and a fixed descriptor budget.

### BPF comparison controls

The first BPF snapshot carries process identities and CPU counters. ProcGlass 0.10.6 has a matched procfs control that reads those fields every 100 ms, refreshes invocation metadata once a second, and uses the same cgroup and GPU collectors and five-minute history as the BPF mode. The normal four-second procfs collector provides a reference with its usual field coverage. [Benchmark commands](../BPF-COLLECTOR.md#100-ms-parity-and-performance-checks)

The harness smoke test on 2026-12-08 used Clang Release and a 119.85 Hz private KWin output with the 1200 × 820 live overview. Two runs per source used six-second tray and visible intervals and the same eight-job build. In the 100 ms CPU-only control, whole-process CPU was 17.84–24.43% of one core in the tray, 14.93–14.97% during the build and 27.93–30.60% in the live window. The corresponding four-second ranges were 2.35–2.40%, 1.18–1.21% and 7.77–8.65%. A separate 100 ms trace observed 60 samples per six-second tray and live interval and 716 confirmed live presentations with zero discards. An isolated procfs probe observed 339 process records per scan and recorded zero missed deadlines across two 20-scan runs. [Paired host comparison](#paired-100-ms-desktop-benchmark)

A separate CPU-only procfs trace warmed the archive for 302 seconds. The following 12-second intervals observed 120 tray samples and 119 live samples. Median sample spacing was 100 ms in each interval. KWin confirmed 1,437 live presentations with zero discards and 8.34 ms median spacing. Resident memory was 106.3 MiB in the unopened tray and 361.5 MiB with the overview open. These diagnostic observations establish the mature procfs control.

### Desktop deadline diagnostics

The 0.10.10 trace records the scheduled slot, completed acquisition and archive time, cgroup and process coverage, desktop acquisition duration, and BPF iterator duration when available. It counts every scheduled slot in the measured interval, including slots without a result. A recorded result is late if it takes at least one full period to complete. The uninstrumented CPU measurements use the process CPU clock and report the user/kernel split at procfs tick resolution.

A Clang Release smoke run at 119.85 Hz on the host accounted for all 60, 113 and 60 scheduled 100 ms procfs samples in the unopened tray, 11.30-second eight-job build, and visible overview respectively. None were late. Median desktop acquisition took 18.56, 13.94 and 21.63 ms respectively. The visible window recorded 717 presentations and zero discards in six seconds. The four-second reference also completed each scheduled sample across all three cases.

In the Arch KVM guest, a separate unprivileged 0.10.10 recorder used the socket-activated BPF helper and completed all 30 scheduled samples in three seconds. Observed spacing was 100–101 ms. The median iterator and recorder acquisition times were 164 µs and 2.15 ms, with a median 2 ms from deadline to completed observation.

### Paired 100 ms desktop benchmark

The 2026-12-08 comparison used 0.10.10 at `b2868fe`, built with Clang 23.1.5 in Release on Arch Linux 7.3.7-zen1-1-zen. The host had a Core i7-5820K and GeForce RTX 3080 Ti with driver 620.85.02. Both fast modes ran the same 1200 × 820 six-row overview on a private 119.85 Hz KWin output with 100 ms hardware sampling, one-second invocation metadata refresh, the existing cgroup and GPU readers, and five minutes of workload retention. The BPF mode used the foreground helper. The matched process fields were PID lifetime and cumulative CPU. The normal four-second procfs mode also supplied its RSS and storage I/O fields.

On the host, the unprivileged probe verified PID and start ticks and bracketed cumulative CPU against procfs for all 12 observations of a process with two workers, including the four observations after the workers exited. Two 120-sample runs per source at 100 ms observed about 389–390 process rows per sample with zero deadline misses and zero reported omissions or unavailable CPU values. Procfs used 8.74–9.20 ms of CPU per sample. BPF used 1.30–1.34 ms including the helper, which accounted for 1.23–1.26 ms. Median acquisition latency was 9.05–9.06 ms with procfs and 1.33–1.37 ms with BPF. The paired isolated CPU savings were 85–86%.

The uninstrumented desktop runs warmed for 32 seconds. Each measured 12 seconds in the unopened tray, a clean eight-job build of `procglass_core` and `procglass_linux` in the tray, and 12 seconds in the visible overview. The source order was procfs, BPF, then the four-second reference in round one, and reversed in round two. Values are percentages of one logical CPU, shown in round order. The total includes user and kernel CPU for the app and any active helper. The kernel split comes from the procfs accounting ticks.

| Phase | Mode | Total CPU | Desktop CPU | Helper CPU | Kernel CPU |
|---|---|---:|---:|---:|---:|
| Tray | Procfs 100 ms | 23.02 / 18.54 | 23.02 / 18.54 | — | 18.17 / 15.25 |
| Tray | BPF 100 ms | 18.14 / 16.83 | 16.72 / 15.39 | 1.41 / 1.44 | 14.75 / 14.08 |
| Tray | Procfs 4 s | 1.98 / 2.06 | 1.98 / 2.06 | — | 1.50 / 1.42 |
| Build | Procfs 100 ms | 16.10 / 17.00 | 16.10 / 17.00 | — | 13.47 / 14.27 |
| Build | BPF 100 ms | 12.53 / 12.83 | 11.51 / 11.86 | 1.02 / 0.97 | 10.73 / 11.12 |
| Build | Procfs 4 s | 1.22 / 1.28 | 1.22 / 1.28 | — | 0.46 / 0.53 |
| Live overview | Procfs 100 ms | 29.46 / 31.86 | 29.46 / 31.86 | — | 22.42 / 24.33 |
| Live overview | BPF 100 ms | 22.06 / 24.30 | 20.67 / 22.92 | 1.39 / 1.38 | 17.67 / 19.42 |
| Live overview | Procfs 4 s | 8.40 / 8.09 | 8.40 / 8.09 | — | 4.92 / 4.58 |

BPF cut total CPU in each paired round by 9–21% in the tray, 22–25% during the build and 24–25% in the overview. The eight-job builds took 10.76 / 10.30 seconds with 100 ms procfs, 10.62 / 11.06 seconds with BPF, and 10.85 / 11.30 seconds with the four-second reference. The timings varied across the two rounds.

Combined voluntary context switches per second, used as a wakeup proxy, rose from about 60 in the tray and 60–61 during the build with 100 ms procfs to 90–91 and 91–94 with BPF. The overview measured 928–929 with procfs and 944–947 with BPF. In the shorter timing runs the fast procfs and BPF modes used about 55 and 60 MiB of combined RSS in the tray.

The separate diagnostic pass warmed each fast source for 302 seconds. Each had published 3,021 workload observations before its tray measurement. The acquisition times below report median and p95 wall time. Desktop acquisition includes the shared readers and attribution input preparation. The helper column covers the kernel iterator read.

| Phase | Procfs slots completed / due | BPF slots completed / due | Procfs desktop ms | BPF desktop ms | BPF helper ms |
|---|---:|---:|---:|---:|---:|
| Tray | 120 / 120 | 120 / 120 | 21.82 / 41.85 | 11.40 / 25.11 | 1.31 / 1.58 |
| Build | 105 / 105 | 112 / 112 | 14.75 / 25.82 | 8.77 / 19.88 | 0.89 / 1.19 |
| Live overview | 120 / 120 | 120 / 120 | 19.89 / 40.54 | 12.80 / 28.68 | 1.33 / 1.59 |

Neither fast source completed a slot late. Median sample spacing was 100 ms in each case. The p95 was 106–110 ms with procfs and 100 ms with BPF. The deadline-to-observation p95 was 42, 26 and 41 ms with procfs and 27, 21 and 30 ms with BPF across the tray, build and overview. Both fast traces observed 105 cgroups and 381–392 process rows per sample across the phases. They reported zero omissions, missing CPU values or group read failures. Procfs recorded five missed process reads during the build.

At mature retention, combined procfs and BPF RSS was 106.33 and 111.49 MiB in the tray, 106.37 and 111.51 MiB during the build, and 325.78 and 331.28 MiB in the overview. Median and p95 presentation spacing were 8.34 ms for both fast modes, with zero discards. Procfs presented 1,435 frames in its 12-second overview window and BPF presented 1,414. Both recorded four multi-refresh intervals. Procfs peaked at 16.69 ms. BPF recorded three 66.75 ms intervals and one 41.72 ms interval in its trace.

The four-second trace warmed for 32 seconds and completed all eight scheduled slots across the three phases. It used 45.84 MiB in the tray and 206.88 MiB in the overview. The overview presented 1,434 frames with zero discards and 8.34 ms median and p95 spacing.

#### Adoption decision

Keep BPF as the preferred opt-in backend for 100 ms workload capture on qualified Linux kernels. Keep the standard workload mode at four seconds. The helper reduces CPU at 100 ms, and the fast BPF tray still uses 17–18% of one logical CPU and around 90 voluntary context switches per second compared with 2% and 60 switches per second at four seconds. The production BPF mode supplies CPU and unified cgroup membership. Use procfs modes for per-process RSS and storage I/O.

The host run's raw timing JSON, parity log and traces are under `build/profiles/bpf-workloads/host-0.10.10/`.

#### Live-scroll retargeting

A workload timestamp 1 ms ahead of the hardware timestamp triggered each original 66.75 ms presentation gap. The chart used that advance as the duration for the whole remaining scroll animation and reached its target on the next frame. In 0.11.1 a retarget preserves the remaining animation time within the sampling period.

The Clang Release rerun used the 1200 × 820 overview on a private 119.85 Hz KWin output. Each source warmed its history for 302 seconds and completed all 450 scheduled workload samples during the 45-second measurement. BPF presented 5,394 frames with 8.34 ms spacing throughout, including 11 real 1 ms timestamp advances. Procfs presented 5,390 frames with 8.34 ms median and p95 spacing and a 16.69 ms maximum. KWin discarded zero frames in either trace. A separate hardware-only diagnostic injected 160 advances in 16 seconds. The old build recorded 145 gaps of 66.75 ms. The fixed build presented every interval at 8.34 ms. The raw traces are under `build/profiles/bpf-pacing-0.11.1/`.

### Kernel and socket qualification

On 2026-12-08, the 0.10.7 Clang Release helper and probe ran in a networkless Arch Linux QEMU/KVM guest with four virtual CPUs, two GiB of RAM, the host's Linux 7.3.7-zen1-1-zen kernel image and systemd 262.2. The foreground helper and the staged service each passed the kernel verifier and the parity test as an unprivileged client. In each mode, 12 snapshots returned 154 process rows and zero omitted or unavailable CPU records. The test process had identical PID and start ticks on both paths. CPU stayed monotonic and within the three-tick allowance of bracketed procfs reads while two workers ran and after they exited.

The manual socket rejected a different UID. With systemd, the installed socket was owned by `root:procglass-monitor` with mode 0660. A nonmember could not connect and the service remained inactive. A group member activated the service, which ran with a dynamic UID, `CAP_BPF` and `CAP_PERFMON`, and `NoNewPrivs`. The first reply required longer than 100 ms during service startup. After the last client left, the helper exited and the socket remained active. Reconnecting launched a new helper PID and returned ten valid 100 ms samples. An override in the guest removed the capabilities for a negative check. The client saw a connection reset and the service journal reported that loading the bundled iterator failed with `EPERM`.

The Release Linux recorder ran as the authorized unprivileged user in the same guest. It observed a valid BPF interval at 100 ms. Stopping the socket and service produced a workload gap at 300 ms and a fresh procfs baseline at 404 ms, with hardware capture still progressing. Restarting the socket activated the service and yielded a fresh BPF baseline at 2,400 ms. These times are elapsed from recorder start and include the deliberate downtime in the test.

### Isolated 100 ms guest comparison

Four order-balanced rounds compared the CPU-only sources in the same guest, with 150 additional sleeping userspace processes. Each arm warmed for ten samples and timed 50 samples at 100 ms. The probe accounts for its own user and kernel CPU with `getrusage`. BPF also includes the change in helper runtime from `/proc/PID/schedstat`. Values are milliseconds per sample. Capture latency is wall time in the probe, including the Unix socket on the BPF path.

| Round | Procfs CPU | BPF CPU, combined | BPF helper CPU | Procfs p50 / p95 latency | BPF p50 / p95 latency |
|---|---:|---:|---:|---:|---:|
| 1 | 5.892 | 0.493 | 0.384 | 6.340 / 7.120 | 0.571 / 0.699 |
| 2 | 4.694 | 0.446 | 0.337 | 5.547 / 6.460 | 0.532 / 0.725 |
| 3 | 6.643 | 0.456 | 0.344 | 6.399 / 8.796 | 0.556 / 0.676 |
| 4 | 6.251 | 0.492 | 0.373 | 6.323 / 7.551 | 0.580 / 0.785 |

Procfs returned 14,500 rows per round. BPF returned 14,500 or 14,501. Both sources reported zero omissions, unavailable CPU records and missed deadlines over all measured samples. The helper used 5,028 KiB of RSS and made 50 voluntary context switches per 50 requests. Its measured runtime and switch count stayed flat during all four procfs arms. These runs measured process identity and CPU collection. [Paired host comparison](#paired-100-ms-desktop-benchmark)

### Unified cgroup identity parity

The 0.10.8 foreground helper in the Arch guest sampled a requested task's unified cgroup ID under RCU. For each BPF process row, the unprivileged probe read `/proc/PID/cgroup` and compared the reported ID with the inode of the corresponding directory in the same cgroup v2 mount. All 155 rows matched in each of three snapshots. A sleeping process moved from `/procglass-first` to `/procglass-second` and then to the root, with observed IDs 2547, 2592 and 1 and unchanged PID and start ticks. CPU-only snapshots on the same socket before and after each membership request carried no cgroup field. This qualifies the numeric ID with a shared cgroup namespace and 64-bit directory inodes.

The 0.10.9 unprivileged recorder used the deployed service and resolved the same process lifetime to the first group at 1,100 ms and the second at 1,200 ms. The change came from the BPF membership field before the next periodic procfs metadata refresh. During cold service activation the first request exceeded the recorder's 100 ms timeout and capture resumed on the next retry.

### RSS and storage I/O experiments

The storage prototype added the signal's accumulated I/O to accounting from each live thread and used the same exit-sequence guard as CPU. Two direct-I/O workers added 8,192 bytes to both reads and writes. The BPF totals equaled procfs before the operations, with both threads alive and after they exited. Access coverage differed. One unprivileged run could open only one of 155 corresponding procfs I/O files, while the privileged iterator returned values for all 155. The Linux procfs implementation gates this file through a ptrace access check. Leave the field disabled until the helper has an explicit access policy for it. [Linux process I/O accounting](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/master/fs/proc/base.c)

The RSS prototype used a separate task-VMA iterator, which holds a reference to the address space while visiting mappings. Reading the RSS counters under that reference matched procfs for every returned process across a 16 MiB allocation and release in the guest. The missing rows all had zero RSS in procfs. A same-guest control took 0.376 ms median across 20 reads. Adding eight processes with 8,192 mappings each increased the median to 12.150 ms (p95 12.826 ms), even though the program emitted just one row per process. The initial release deferred BPF RSS because the scan cost scaled with the number of mappings. The ordinary procfs mode supplied per-process RSS and storage I/O. [Linux task-VMA iterator](https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/master/kernel/bpf/task_iter.c)

#### First-mapping BPF RSS at 100 ms

The 2026-12-11 prototype added RSS to the 0.12.16 task iterator alongside CPU and cgroup identity. For a process with an address space, it calls the open-coded task-VMA iterator once for the first available mapping, reads the file, anonymous and shared RSS counters while the iterator holds the address space, then destroys the iterator. It reports an unavailable field if the iterator cannot supply the mapping or counters. The kernel can skip a contended mapping inside that single call. [Linux task-VMA iterator](https://github.com/torvalds/linux/blob/master/kernel/bpf/task_iter.c) · [RSS counter semantics](https://github.com/torvalds/linux/blob/master/include/linux/mm.h)

The verifier accepted the prototype in the four-vCPU Arch KVM guest on Linux 7.3.7-zen1-1-zen. The probe bracketed each BPF snapshot with procfs stat field 24 reads and joined by PID and lifetime start ticks. All 243 stable positive-RSS comparisons matched exactly across six snapshots, including before, during and after touching 16 MiB of anonymous memory in each fixture. The 112 rows without an address space in each snapshot had zero RSS in procfs. There were no missing positive readings.

The Clang 23.1.5 Release probe ran two rounds in reverse order per fixture, with ten warm-up scans and 50 measured scans per arm at 100 ms. The control used eight sleeping processes with 42 mappings each. The stress fixture used the earlier alternating-protection pattern to add about 8,192 mappings per worker. CPU is mean probe-thread user plus kernel time per scan. Wall time starts when the probe wakes and includes reading the entire iterator stream or procfs scan. Values are in milliseconds.

| Collection path | Control CPU | Control wall p50 / p95 | Mapping-heavy CPU | Mapping-heavy wall p50 / p95 |
|---|---:|---:|---:|---:|
| BPF task iterator, CPU and cgroup | 0.265 | 0.259 / 0.324 | 0.255 | 0.253 / 0.389 |
| BPF task iterator, CPU, cgroup and first-mapping RSS | 0.314 | 0.326 / 0.402 | 0.314 | 0.323 / 0.384 |
| BPF full mapping walk, RSS | 0.785 | 0.807 / 0.912 | 27.168 | 27.650 / 30.496 |
| Procfs PID discovery and stat read for RSS | 2.493 | 2.477 / 3.492 | 2.342 | 2.447 / 2.651 |

Both BPF RSS arms recorded 33 resident readings in every timed scan. The first-mapping arm also returned the existing CPU and cgroup fields. Adding RSS cost 49–59 µs of CPU per scan, or about 0.05–0.06% of one logical CPU at 10 scans per second. None of the 800 measured scans missed a deadline. The longest first-mapping scan was 0.596 ms. This qualifies the technique for an integration experiment on the tested kernel. The timings cover standalone collection, excluding socket transport, desktop work and CPU charged to other kernel threads. The fixtures held their mapping layouts steady. Prototype sources, guest logs and per-scan timings are under `build/profiles/first-mapping-rss/`.

The 0.12.17 helper matched procfs stat over a 16 MiB allocation and release for an unprivileged client in both foreground and systemd modes in the same guest. With eight mapping-heavy workers, each mode answered 30 requests at 100 ms while alternating CPU, CPU with cgroup, and CPU with cgroup and RSS. Maximum socket latency was 762 µs for foreground and 687 µs for socket activation after warm-up. A test build with a missing VMA kernel function selected the base iterator and answered all 30 requests with CPU and requested cgroup fields, with RSS unavailable. The recorder fixture separately verified reconnecting to an older helper. Guest evidence is under `build/profiles/bpf-rss-default-0.12.17/`.

### Split collection costs and coverage

A 0.11.8 diagnostic recorded thread CPU separately for each collector phase on the Arch host. Cgroup sampling walked 105 groups. Five topology refreshes averaged 3.208 ms each. Across 40 counter reads, `cpu.stat` averaged 1.776 ms and `io.stat` averaged 0.510 ms per scan. I/O covered one of the 105 groups. The other reads recorded unavailable counters, and the fixture checks rates for readable counters. These measurements include diagnostic instrumentation and ran at the production cadence. The earlier uninstrumented, back-to-back cache test measured 0.748 ms per scan, compared with 1.512 ms with a full walk every time.

NVML utilization and client memory queries averaged 4.069 and 4.064 ms of thread CPU respectively in that diagnostic. At one query of each type per 500 ms, those costs correspond to 1.63% of a logical CPU. The earlier 100 ms diagnostic measured 5.35% for both queries together. Those are phase measurements from separate runs. The native RTX 3080 Ti probe captured six timestamped utilization observations and 16 client VRAM snapshots for its Vulkan workload. Each matched the original process lifetime. Two harvests delivered multiple utilization timestamps. An AMD sysfs fixture checked that aggregate measurements remain available when client measurements are absent. A simulated NVML provider checked duplicate samples, empty measured VRAM, overflow, device loss and recovery. Raw data and probe sources are under `build/profiles/workload-phase-cost-0.11.8/` and `build/profiles/device-observations-0.11.7/`. [NVML process utilization](https://docs.nvidia.com/deploy/nvml-api/620/api/group__nvmlDeviceQueries.html)

The invocation probe ran an order-balanced parallel Clang Release build of the ProcGlass core and Linux targets while reading the 100 ms BPF archive. It counted each observed PID and start tick in the build's transient cgroup once.

| Metadata path | Labeled lifetimes | Median time to first label | Maximum time to first label | BPF samples during builds |
|---|---:|---:|---:|---:|
| 0.11.1 one-second sweep | 49 / 54 | 500 ms | 800 ms | 233 |
| 0.11.8 targeted reads | 50 / 52 | 100 ms | 102 ms | 236 |

The numerator counts tasks with a label during the build. Workers can exit before a metadata read. An exec that changes a surviving task's invocation is caught by five-second revalidation in the iterator mode. The controlled exec probe kept the PID and start ticks and updated the executable label without losing a CPU delta. Raw traces are under `build/profiles/invocation-cache-0.11.6/` and `build/profiles/invocation-churn-0.11.8/`.

The 0.11.9 recorder retains a successful first label when the asynchronous reply arrives after the process has exited. A native burst labeled 183 of 184 distinct observed lifetimes in the transient cgroup. The median time to first label was 200 ms and the maximum was 300 ms. All 25 process deadlines completed with a maximum completion delay of 36 ms. The bounded mailbox test rejected an overdue submission while processing the preceding 64 requests. A separate GPU fixture leaves PID-only readings unresolved when a bracketing scheduler snapshot contains more than one lifetime for that PID.

### Experimental scheduler accounting

The 0.11.8 Clang Release helper loaded in the four-vCPU Arch KVM guest running the host's Linux 7.3.7 kernel. A cap of 16 entries forced 30,817 dropped event updates. Restarting with the normal bound and reconnecting both restored clean captures. The two clean parity runs each observed all eight short workers that exited between snapshots. A two-thread workload kept running through 24 publications, including a deliberate CPU migration. Over about 4.59 core-seconds, event CPU differed from the iterator by at most 2.00 ms and from the tick-based procfs reading by at most 4.08 ms. An earlier reconnect trial stopped after 18 snapshots. The diagnostic rerun completed both 24-snapshot trials.

Each timing arm used a five-second guest window with 50 requests. The build arms compiled 32 copies of the project's two BPF programs with four parallel Clang jobs. All eight arms completed their deadlines with zero omissions. The table gives mean CPU as a percentage of one vCPU. Whole-guest kernel CPU includes work outside the client and helper.

| Guest workload | Iterator client + helper | Event client + helper | Iterator whole-guest kernel CPU | Event whole-guest kernel CPU |
|---|---:|---:|---:|---:|
| Idle | 0.55% | 0.43% | 1.39% | 0.60% |
| Parallel compile | 0.61% | 0.41% | 10.15% | 10.25% |

The scheduler hooks executed for 1.945 ms across 2,871 calls in a separate build window with BPF program runtime statistics enabled. That was 0.039% of one vCPU over the window. Counters stopped advancing when the last client disconnected. The event mode observed 11–14 process rows per idle snapshot on average. The iterator observed 142–150, including dormant processes. The event backend remains experimental because its cgroup observations depend on a process running. The iterator remains the production 100 ms backend. Raw logs are under `build/profiles/scheduler-events-0.11.8/`. [Kernel runtime accounting](https://raw.githubusercontent.com/torvalds/linux/master/kernel/sched/fair.c)

### Warmed desktop comparison

On the Arch/KDE host, Clang Release 0.11.1 and 0.11.8 used the same foreground iterator helper with CPU and cgroup membership requested at 100 ms. Both recorded aggregate hardware at 100 ms and warmed for 302 seconds before timing. The workload combined a 20-second unopened tray window, the same parallel build of the ProcGlass core and Linux targets while in the tray, and a 20-second overview window on a private 119.85 Hz KWin output. The order was reference, iterator, iterator, reference. Trace collection ran separately.

| Mode | Workload | Combined CPU | User CPU | Kernel CPU | Helper CPU | RSS MiB | Voluntary switches / s | Build seconds |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| 0.11.1 | Tray | 18.80% | 2.85% | 15.98% | 1.53% | 111.22 | 90.3 | |
| 0.11.8 | Tray | 5.90% | 1.20% | 4.70% | 1.50% | 116.35 | 88.5 | |
| 0.11.1 | Parallel build | 13.04% | 1.60% | 11.40% | 1.12% | 111.24 | 94.4 | 11.883 |
| 0.11.8 | Parallel build | 4.28% | 0.78% | 3.48% | 1.09% | 116.42 | 91.7 | 11.482 |
| 0.11.1 | Live overview | 25.59% | 5.08% | 20.58% | 1.54% | 351.29 | 953.9 | |
| 0.11.8 | Live overview | 12.91% | 4.03% | 8.85% | 1.58% | 327.21 | 958.5 | |

CPU values are percentages of one logical CPU. Combined CPU includes the desktop and helper and uses their process CPU clocks. User and kernel columns use tick-based accounting, and helper CPU is already included in the other CPU totals. Voluntary context switches indicate how often each process blocks and resumes across the window. The two 0.11.8 tray readings were 6.02% and 5.77%. The 500 ms capture reduced mean tray CPU by 68.6% and remained above the 4–5% target. The helper accounted for about 1.50 percentage points. The separate phase diagnostic attributed about 1.63 points to GPU client queries at the 500 ms cadences. Raw CPU timing and pacing traces are under `build/profiles/workload-cost-host-0.11.8/`.

A paired NVML query diagnostic tried a smaller caller buffer and the newer utilization API. The driver rejected 64 utilization entries with an insufficient-size result and requested 72. Using 32 entries for each VRAM query changed median CPU from 3.253 to 3.136 ms. The newer utilization API and the existing API each returned 88 samples over 48 trials. Their median CPU costs were 1.606 and 1.576 ms respectively. The collector continues to use the existing utilization query. Raw data are under `build/profiles/workload-client-cadence-0.11.8/query-capacity/`. [NVML query semantics](https://docs.nvidia.com/deploy/nvml-api/620/api/group__nvmlDeviceQueries.html)

In the separate diagnostic run, both releases completed every scheduled 100 ms process sample. The 0.11.8 trace completed 200 tray, 118 build and 200 overview samples. It read service counters 40, 23 and 40 times across the corresponding windows. The p95 deadline-to-completion times fell from 37, 25 and 39 ms to 7, 8 and 8 ms. Both overview traces had zero discarded presentations. The 0.11.1 trace presented 2,398 frames and 0.11.8 presented 2,397. Median, p95 and maximum presentation spacing were each 8.344 ms in both runs. These diagnostic arms warmed for 12 seconds before the same workload sequence.

### GPU client cadence trial

A matched Clang Release experiment changed only the two fast-mode GPU client deadlines in 0.11.8. It warmed each arm for 60 seconds with the same helper and nested output, then ran the same tray, parallel build and live overview windows. Process CPU, BPF membership and hardware remained at 100 ms. Service counters remained at 500 ms.

| Client utilization / VRAM cadence | Tray CPU | Parallel build CPU | Live overview CPU | Build seconds |
|---|---:|---:|---:|---:|
| 500 ms / 500 ms | 6.06% | 4.35% | 12.26% | 12.523 |
| 1 s / 2 s | 4.92% | 3.41% | 11.28% | 11.827 |

Combined tray CPU includes 1.55 percentage points from the helper and 3.37 from the desktop in the slower arm. Tray RSS at this warmup was 69.80 and 69.82 MiB respectively. Voluntary switches were 88.0 and 89.1 per second. The separate trace of the slower arm completed 200 tray slots, 116 build slots and 200 overview slots. Its p95 deadline-to-completion times were 7, 6 and 7 ms, and there were no omissions. Both arms presented 2,397 frames in the 20-second overview interval. All presentation gaps were 8.344 ms, with zero discards.

A native Vulkan client probe at the slower cadences returned five GPU utilization observations and four VRAM snapshots, all matched to the observed lifetime. Utilization kept the individual driver timestamps. The one-second harvest affects when the readings reach the UI, and the two-second VRAM cadence sets when a new state can be observed. GPU and VRAM totals continue to follow the configurable hardware interval. Raw timing and the device trace are under `build/profiles/workload-client-cadence-0.11.8/`.

### ProcGlass 0.12.0 retention qualification

The production cadence is one second for buffered client GPU utilization and two seconds for client VRAM snapshots. The 100 ms iterator remains the qualified fast backend. The scheduler backend remains a manual experiment. Its hook costs were measured in the Linux KVM guest. The physical Arch/KDE desktop timings below used the rich iterator for fast workload capture and no scheduler hooks.

The ordinary `--workloads` control ran with 100 ms hardware capture, four-second procfs process and service sampling, and its original GPU client cadence. Its 302-second warmup and timed workloads used the same setup as the fast modes. CPU is expressed as a percentage of one logical CPU. RSS and voluntary switches include the desktop and any running helper for the selected mode.

| Mode | Workload | Combined CPU | User CPU | Kernel CPU | Helper CPU | RSS MiB | Voluntary switches / s | Build seconds |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Four-second procfs | Tray | 2.10% | 0.65% | 1.45% | | 49.01 | 60.2 | |
| Four-second procfs | Parallel build | 1.42% | 0.51% | 0.94% | | 49.01 | 60.5 | 11.662 |
| Four-second procfs | Live overview | 8.44% | 3.85% | 4.60% | | 212.38 | 924.5 | |
| 0.12.0 iterator | Tray | 4.82% | 1.15% | 3.65% | 1.55% | 116.36 | 89.6 | |
| 0.12.0 iterator | Parallel build | 3.47% | 0.67% | 2.75% | 1.05% | 116.38 | 92.3 | 11.991 |
| 0.12.0 iterator | Live overview | 11.58% | 4.75% | 6.90% | 1.57% | 364.40 | 954.9 | |

The four-second control completed all 5 tray, 2 build and 5 overview process and service slots in the separate trace. The overview presented 2,396 frames with zero discards. Its median and p95 spacing were 8.344 ms, with a longest gap of 16.687 ms. Raw control timing and diagnostics are under `build/profiles/workload-client-cadence-0.11.8/ordinary/`.

The final 0.12.0 binary ran for 302 seconds before timing. Its tray used **4.82% of one logical CPU**, including **1.55 percentage points** from the helper and **3.27** from the desktop. It met the 4–5% target in this run after the five-minute retention window filled. The 60-second paired cadence trial measured 4.92%. Kernel time still accounted for 3.65 points in the final tray window. Compared with the warmed 0.11.1 pair mean, the final release used about 74% less tray CPU. Final tray RSS was about 5 MiB above the reference mean, and live overview RSS was about 13 MiB above it. Raw release timing and diagnostics are under `build/profiles/workload-mature-0.12.0/`.

In the separate 0.12.0 trace, all 200 tray, 115 build and 200 overview process deadlines completed. There were 40, 23 and 40 service observations, with 106 cgroups in each. Process spacing ranged from 99 to 101 ms and service spacing from 497 to 502 ms. Their medians were 100 ms and 500 ms in all three windows. The p95 deadline-to-completion times were 8, 7 and 6 ms. No membership IDs were unresolved and no samples reported omissions or unavailable CPU. The overview presented 2,397 frames, with every presentation 8.344 ms apart and zero discards.
