# Windows capture and desktop costs

Measured on Windows 11 x64 build 26200 with an Intel Core i7-5820K (12 logical processors), GeForce RTX 3080 Ti, NVIDIA 616.64, a 3840 × 2160 display at 120 Hz and 200% Windows scaling. LLVM-MinGW Clang 23.1.4 and Ninja built Release binaries. The collector at `149cec4` uses 100 ms hardware and 500 ms process intervals with five-minute retention. The default layout tracks CPU, RAM, GPU, VRAM, disk and network.

## Windows attribution milestone

0.17.0 closes R-085 through R-090 on build 26200. The [3,000-burst repeat](#repeating-the-fast-control-after-the-worker-stall) matched CPU cycles, working sets, all-disk charges, loopback TCP and dedicated memory at 100 ms. CPU time alone resolved 2,953. [Reopening after exit](#bursts-while-the-timeline-is-hidden) recovered 2,975/2,975 comparable fast intervals and 595/595 grouped intervals in separate desktop trials. The 500 ms default limits [resident cost](#cost-with-independent-wddm-polling). See [sleep and automatic resume](#sleep-and-automatic-resume) for native gap handling.

The [GPU coverage audit](#gpu-coverage-across-3000-scheduled-intervals) includes wider intervals and gaps. A WDDM engine ranking spans about one second even at the fast setting. The [remaining qualification](../ROADMAP.md#r-093--extend-windows-network-and-gpu-hardware-coverage) covers older Windows 11, remote loss, concurrent physical links, GPU reset and replacement. [Adjacent GPU worker attribution](../ROADMAP.md#r-094--qualify-per-process-gpu-engine-activity-at-100-ms) remains unqualified. Device-wide counters cannot fill it.

The [optional NVIDIA build](#optional-windows-nvidia-recorder) adds calibrated 100 ms execution and bandwidth for the entire supported GPU. [Power and memory costs](#windows-nvidia-recording-costs) keep it off by default. It leaves the process ranking on its original WDDM window.

## Windows process cadence

On 2026-12-15, paired Windows Clang Release 0.16.3 recorders sampled the same Windows 11 x64 desktop without elevation. Hardware stayed at 100 ms. The recorders ran without a tray or renderer. A separate pair was collecting the five-minute memory sample in the background. Each row gives two runs in order.

Each worker trial launched 20 single-threaded workers, four each targeting 50, 150, 300, 650 and 1,100 ms. The harness read final kernel plus user time and lifetimes from the original process handles. Each probe matched both PID and creation time, counted discoveries and usable two-scan deltas, and integrated the observed CPU over actual scan intervals. Uncovered time is the median lifetime outside the first and last observed timestamps among workers with a delta. The build used six parallel slots in a fresh headless build tree.

| Workload | Period | Found / 20 | Usable / 20 | CPU recovered | Uncovered ms | Recorder CPU ms/s | Timer wakes/s | Scan p50 / p95 ms |
| --- | ---: | --- | --- | --- | --- | --- | --- | --- |
| Idle | 500 ms | — | — | — | — | 30.8, 1.0 | 10.3, 10.0 | 2 / 6, 2 / 6 |
| Idle | 100 ms | — | — | — | — | 28.1, 6.2 | 10.2, 10.1 | 2 / 2, 1 / 2 |
| Workers | 500 ms | 10, 12 | 8, 8 | 43.5%, 43.7% | 384, 385 | 1.3, 28.2 | 11.1, 10.7 | 5 / 6, 5 / 6 |
| Workers | 100 ms | 20, 20 | 16, 16 | 79.3%, 80.2% | 109, 110 | 31.5, 38.1 | 11.8, 11.2 | 1 / 6, 2 / 6 |
| Workers and build | 500 ms | 12, 12 | 8, 8 | 43.5%, 42.9% | 387, 384 | 5.1, 17.2 | 10.1, 10.0 | 7 / 11, 7 / 13 |
| Workers and build | 100 ms | 17, 17 | 13, 13 | 78.4%, 78.2% | 109, 111 | 38.5, 55.9 | 11.0, 10.3 | 2 / 10, 2 / 10 |

The builds accounted for 3,969 and 3,984 ms at 500 ms versus 7,156 and 7,266 ms at 100 ms, against 9,125 and 9,297 ms of worker CPU. All paired trials covered the full aggregate CPU span. The process reader missed about 93 of 212–229 enumerated rows per scan across the desktop. Short-lived workers entirely between scans are absent from this denominator. Timer wakes count successful returns from the recorder's waitable timer, including early wakes. CPU uses GetProcessTimes with coarse accounting on short runs, so individual idle measurements vary widely.

Reading the entire parent tree on every scan initially took 6 ms at the median at idle for both periods. Reading it once on discovery reduced the median to 1–2 ms. During builds the 100 ms median fell from 7 to 2 ms and CPU cost from 84.4 and 78.1 to 38.5 and 55.9 ms/s. A new process still pays for a full tree snapshot. The PID buffer costs an additional 64 KiB.

A separate eight-second check counted access-denied errors from OpenProcess. They explained 1,598 of 1,600 missed rows at 500 ms and all 7,614 at 100 ms. These are repeated observations, not unique lifetimes. No permission prompts or retries with stronger rights were used.

In the 302-second paired run including build churn before the discovery optimization, each recorder retained all 300,000 ms of CPU coverage. At 500 ms, 600 process intervals took 34.17 MiB of private commit for the probe, rising to 41.25 MiB with an owned publication. At 100 ms, 3,000 intervals took 59.90 and 92.52 MiB respectively. The measurement includes the hardware recorder and excludes desktop rendering.

Repeating the five-minute run with discovery-only snapshots during native builds and tests retained the full 300,000 ms hardware history at both cadences. At 500 ms, 600 intervals used 34.31 MiB before and 41.48 MiB after publication. At 100 ms, 2,999 intervals used 60.18 and 92.82 MiB. The recorder used 12.7 versus 31.4 CPU ms/s and 10.3 versus 10.9 timer wakes/s. The p95 scan times rose to 42 and 34 ms during this mixed workload. These longer runs had different background activity, so use the paired short trials above for the optimization comparison.

Use `--workloads-100ms` when locating bursts matters. Keep 500 ms for routine monitoring. The ring holds 601 or 3,001 frames, including a boundary slot. Both modes retain five minutes and cap process observations at 2,048 per scan. Earlier timing results for the standalone reader are [here](attribution.md#windows-process-source).

Build `procglass_sampler_probe` with `windows-clang-headless-release`. Run the following in a Windows CPython environment. Repeat with a fresh build directory. For idle and five-minute retention, run the probe directly with `procglass 500` or `procglass 100` and press Enter after 15 or 302 seconds.

```powershell
$probe = "build/windows-clang-headless-release/procglass_sampler_probe.exe"
python tools/windowsCadence.py $probe
cmake --preset windows-clang-headless-release -B build/cadence-work -DBUILD_TESTING=OFF
python tools/windowsCadence.py $probe build/cadence-work
```

### R-085 process reader baseline

On 2026-12-16, two repetitions of the paired worker trials above used the existing per-PID reader at `c0d865a` (0.16.23). Windows 11 Pro x64 build 26200, Core i7-5820K, Clang 23.1.4, `windows-clang-headless-release`. Each repetition ran the 20 workers alone and then with a fresh six-way build. The two recorders shared the same workers and sampled hardware every 100 ms. Each cell lists both runs in order.

| Workload | Process interval | Found / 20 | Usable deltas / 20 | Worker CPU recovered | Scan p50 / p95 (ms) | Recorder CPU (ms/s) |
| --- | ---: | --- | --- | --- | --- | --- |
| Workers | 500 ms | 11, 12 | 8, 8 | 43.5%, 43.4% | 6 / 6, 6 / 9 | 29.5, 30.7 |
| Workers | 100 ms | 20, 20 | 15, 16 | 79.8%, 81.2% | 2 / 7, 1 / 7 | 48.6, 26.3 |
| Workers and build | 500 ms | 12, 12 | 8, 8 | 43.1%, 43.3% | 8 / 11, 8 / 12 | 30.8, 21.5 |
| Workers and build | 100 ms | 16, 16 | 12, 12 | 77.4%, 79.4% | 2 / 11, 2 / 13 | 45.1, 71.2 |

During builds the original worker handles recorded 9,140.6 and 8,953.1 ms of CPU. The 100 ms recorder recovered 7,078.1 and 7,109.4 ms. Across all processes, access denial accounted for 30,486 of 30,492 missed rows at 100 ms and 6,315 of 6,317 at 500 ms. These counts include repeated attempts on the same process. The probe cannot determine how many undiscovered workers ran entirely between scans. Recorder CPU uses the reported capture endpoint as the elapsed time estimate.

### Windows process snapshots

On 2026-12-16, the 0.16.25 recorder used the same paired 20-worker trial and six-way fresh builds as the per-PID reader, on Windows 11 Pro x64 build 26200 with `windows-clang-headless-release`. These repetitions used different workers from the earlier baseline. Each pair shared the same original worker handles. The probes recorded their own CPU and private commit, including a separate owned publication at the end. CPU per second uses the capture endpoint as the duration estimate.

| Workload | Period | Found / 20 | Usable / 20 | CPU recovered | Scan p50 / p95 ms | CPU ms/s | Published MiB |
| --- | ---: | --- | --- | --- | --- | ---: | ---: |
| Workers | 500 ms | 12, 12 | 6, 7 | 31.9%, 37.3% | 2 / 3, 2 / 3 | 3.8, 8.9 | 55.92, 55.73 |
| Workers | 100 ms | 19, 19 | 14, 15 | 80.8%, 80.4% | 2 / 3, 2 / 3 | 34.8, 52.9 | 150.72, 150.70 |
| Workers and build | 500 ms | 12, 13 | 5, 5 | 36.6%, 26.6% | 4 / 9, 2 / 3 | 16.7, 9.2 | 55.71, 55.88 |
| Workers and build | 100 ms | 19, 18 | 15, 14 | 82.9%, 81.3% | 4 / 10, 3 / 4 | 57.3, 45.8 | 151.09, 150.71 |

All 752 scans used snapshots. No listed process was missed or denied for CPU and working set. Path access is independent. The build workers consumed 8,671.9 and 9,265.6 CPU ms. At 100 ms, two-scan deltas recovered 7,187.5 and 7,531.2 ms. At 500 ms they recovered 3,171.9 and 2,468.8 ms. Results depend on the phase of a worker relative to the deadlines. Missing workers and the two edges of each lifetime remain unmeasured. The additional process coverage also pushes this host past the 256-row reservation into 512 rows per frame. Private commit before publication was 89.75–90.23 MiB at 100 ms and 42.35–42.95 MiB at 500 ms.

### CPU at process start and exit

On 2026-12-16, 0.16.26 repeated the paired Windows 11 Pro x64 build 26200 trials with `windows-clang-headless-release`. These runs include a first CPU delta only for a lifetime that began between two observed snapshots. After discovery the recorder holds at most 64 limited-query handles for short workers. A final delta requires a matching lifetime, a signaled handle and an exit between the preceding and current queries. Timing uses the full elapsed scan interval. A missed lifetime contributes no measured CPU.

| Workload | Period | Found and usable / 20 | Final readings | CPU recovered | Scan p50 / p95 ms | CPU ms/s | Published MiB |
| --- | ---: | --- | --- | --- | --- | ---: | ---: |
| Workers | 500 ms | 12, 12 | 12, 12 | 83.0%, 83.9% | 2 / 3, 2 / 2 | 26.5, 5.1 | 47.75, 44.52 |
| Workers | 100 ms | 19, 19 | 19, 19 | 99.3%, 99.3% | 2 / 3, 2 / 3 | 33.6, 31.0 | 110.73, 110.62 |
| Workers and build | 500 ms | 14, 13 | 13, 13 | 90.9%, 87.4% | 3 / 4, 3 / 6 | 7.0, 11.7 | 47.69, 47.78 |
| Workers and build | 100 ms | 18, 18 | 18, 17 | 98.7%, 98.6% | 3 / 4, 3 / 4 | 51.5, 36.7 | 110.91, 110.75 |

During the two fresh builds, original handles measured 9,281.2 and 9,156.2 ms of worker CPU. The 100 ms recorder recovered 9,156.2 and 9,031.3 ms. The 500 ms recorder recovered 8,437.5 and 8,000.0 ms. Every scan used the snapshot and no CPU or working-set queries were denied. Compared with 0.16.25 the new reader recovered more CPU at both periods. The observed 100 ms private commit after publication fell from about 151 to 111 MiB. Rounding reservations to multiples of 64 rows avoids doubling 3,001 frames at 257 processes but can require more growth steps on larger desktops.

**Separate instrumented repetitions** Add `--diagnose` as the last argument to the cadence script, using a fresh build directory per trial. Each worker's original creation and exit times were compared with the FILETIME brackets around every snapshot. At 100 ms exactly one worker per standalone run and two per build ran wholly between scans. At 500 ms those counts were seven and eight alone, six and seven with builds. There were no other missed workers. The two build trials recovered 97.7% and 98.5% at 100 ms and 88.5% and 88.9% at 500 ms.

Both periods peaked at 256 process handles at scan boundaries, including 21 held for exits. Among all desktop lifetimes, exit-handle access was denied zero and two times at 100 ms and zero and one time at 500 ms. Including denials, six and six exit lookups were omitted at 100 ms and two and two at 500 ms. Ordinary C++ allocation calls across the probe between its fourth and last scans were 3,354 and 3,371 at 100 ms and 860 and 868 at 500 ms. This includes new identities, path lookups and capacity growth during churn. It excludes publication and does not establish zero warmed allocations for a stable recorder. The process-scan fixture checks stable allocations separately.

**Alternating workers** Run `procglass_windows_process_test.exe --bursts` from the Release build directory. Two child processes took turns touching 32 MiB for 20 successive deadlines. The captured job ranked the expected worker first on 20/20 CPU intervals and 20/20 working-set observations. The first run's intervals lasted 99–105 ms. The CPU delta ends at the observation and the working-set gauge starts there. The final scan closes the last gauge interval. The test checks each child's PID, recorded parent and job.

### Five-minute recording and tray activation

Windows Clang Release, 2026-12-15. Both samplers ran simultaneously during desktop builds and tests. The recorder ran for 302 seconds before the first full publication. Both kept 300,000 ms of CPU, low-memory and disk queue coverage. Ready-thread coverage was 299,710 ms at the default cadence and 300,000 ms in fast mode. The last ready-thread measurement can precede the hardware endpoint.

| Process period | Process frames | Private MiB before / after publication | CPU ms/s | Timer wakes/s | Scan p50 / p95 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 500 ms | 600 | 36.79 / 44.08 | 16.9 | 10.6 | 2 / 51 |
| 100 ms | 3,001 | 62.36 / 95.20 | 38.4 | 11.0 | 2 / 42 |

Use `procglass_windows_tray_test --history` and `--history-100ms` to exercise live recording for 312 seconds. Each instance uses its own hidden Windows message window and single-instance activation, updates the default tray graphs and tooltips, and substitutes a notification callback for Explorer. It opens no Vulkan window and writes no preferences. A second instance requests the first full publication around eight seconds. The check compares a second of CPU history and the process frame at the last timestamp shared by both samplers. It disables RAM capture from seconds 90 to 95, then reopens at 302 seconds. The held frame must survive a producer wrap until the next publication at 312 seconds, when the original interval must have expired.

The first trial compared a CPU window ending at the newest process timestamp. That check failed at 500 ms because the newest CPU interval can still be open. After limiting the comparison to completed data from both samplers, both cadences passed. The same process frame and CPU mean were available at the second open. The deliberate gap had zero RAM coverage from seconds 91 through 94. Unsupported stall fractions and CPU and disk temperatures also had zero coverage. The expired interval was absent at the third open.

| Process period | CPU coverage in 300,000 ms | RAM coverage in 300,000 ms | Frames with missed processes / retained frames |
| --- | ---: | ---: | ---: |
| 500 ms | 297,337 ms | 292,238 ms | 600 / 600 |
| 100 ms | 291,379 ms | 286,280 ms | 2,935 / 2,935 |

The tray runs overlapped builds, other probes and test suites. Both have real gaps beyond the deliberate 5,099 ms difference between RAM and CPU coverage. These gaps were left unfilled. Missed processes include protected processes. The measurements do not isolate the cause of the gaps or establish their expected frequency on an idle desktop.

In a 40-second observation after the first publication the hidden tray test used 11.7 and 29.7 CPU ms/s and 48.20 and 74.23 MiB working set at 500 and 100 ms respectively. The earlier real tray measurements below include different shell and renderer costs. The two tests ran together and these numbers cannot establish a change in real Explorer or Vulkan cost.

A six-way headless build, the 20 short workers, a local disk and TCP workload and the two D3D11 probes ran during the repeat. Using separate worker process handles as ground truth, the cadence harness measured 9,093.8 ms of worker CPU. The default discovered 12 workers and had deltas for eight, accounting for 3,859.4 ms (42.4%). Fast mode found 18 and had deltas for 12, accounting for 7,109.4 ms (78.2%). Both GPU workers had the expected distinct activity and allocation rankings. Dedicated memory again matched the independent Windows counters byte for byte.

### Tray reopen after contributor integration

On 2026-12-16 two Windows Clang Release 0.16.42 instances of `procglass_windows_tray_test` ran together for 312 seconds on build 26200. Both overlapped builds and CTest. The test substitutes shell notifications, uses the native single-instance activation and coalescing recorder events, and publishes reader-owned history. Each trial retained the original process frame and CPU mean on reopening, kept a stalled reader valid through eviction and expired the original interval on the subsequent publication. Both preserved the deliberate RAM gap. Neither ran a Vulkan renderer or measured a controlled burst.

| Process period | Retained process frames | Frames reporting missed processes | CPU coverage | RAM coverage | RAM coverage inside the disabled interval |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 3,000 | 0 | 300,000 ms | 294,901 ms | 0 ms |
| 500 ms | 601 | 0 | 300,000 ms | 294,903 ms | 0 ms |

A frame count is not a deadline count. A frame can be clipped at the retention boundary. Zero missed processes in the snapshot does not imply access to every per-process network counter.

### Scheduled bursts over five minutes

Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, Windows Clang headless Release 0.16.46, 2026-12-16. Run the tests separately. Both keep the hardware interval at 100 ms. The Python controller uses two distinct job trees, a temporary 256 KiB direct-I/O file per worker, IPv4 TCP loopback and two D3D11 clients on the same adapter. No trace, elevation, system input, external network traffic or saved preferences are involved.

```powershell
cmake --build --preset windows-clang-headless-release --target procglass_windows_history_probe
$probe = "build/windows-clang-headless-release/procglass_windows_history_probe.exe"
python tools/windowsHistory.py $probe 100 build/history-fast.csv
python tools/windowsHistory.py $probe 500 build/history-normal.csv
python tools/windowsHistoryReport.py build/history-fast.csv 100
python tools/windowsHistoryReport.py build/history-normal.csv 500
```

[Workload controller](../../tools/windowsHistory.py) · [Native reader and worker](../../tools/windowsHistoryProbe.cpp) · [Analysis](../../tools/windowsHistoryReport.py)

After ten seconds of warm-up, each hardware publication starts the next burst. The jobs alternate every 100 ms. Each active worker touches 48 MiB, reads or writes 256 KiB and consumes about 32 ms of elapsed time. The job's TCP hub sends or receives 128 KiB to or from two peers. A separate worker allocates and clears a 64 MiB D3D11 texture. The idle job releases both allocations. Independent QPC stamps bracket these operations. The two jobs reverse direction every other pair. A final drain allows the last client observation to acquire a lifetime. This workload is synchronized to the recorder. It tests adjacent winners and does not estimate discovery of arbitrary bursts wholly between scans.

The logs contain one line per received hardware publication. Missing deadlines count against the expected grid. Times ending in `_due` are scheduled capture milliseconds, `ready` is the time a reader owned its copy, and `qpc` and worker timestamps use the listed counter frequency. GPU timestamps use their own frequency. The hardware mask uses bits 0–4 for CPU, RAM, disk, interface and VRAM totals. The leader masks use bits 0–3 for the machine-wide winning job and expected worker on CPU, RAM, disk and network. Missing GPU rows use −1. A repeated observation is counted once. A late observation became queryable at or beyond the next deadline. Partial counts overlap timing categories. They include missing process reads, denied network queries, or omitted WDDM rows as applicable.

[100 ms log](windows-mixed-100ms-0.16.46.csv.gz) · [500 ms log](windows-mixed-500ms-0.16.46.csv.gz). The report script also accepts the gzip files directly.

#### Scheduled observations

The last two columns give nearest-rank p50 / p95 / p99 in milliseconds from the scheduled deadline. Observation is the measurement timestamp for a point or the end of an interval. Delivery includes publication to a consumer. The hardware row applies separately to CPU, physical RAM, disk, interface and total VRAM. A working-set reading at the scan boundary applies to the interval beginning at that boundary, so its label in history arrives one process scan later.

| Process target | Stream | On time | Late | Missed | Partial | Observation | Delivery |
| --- | --- | ---: | ---: | ---: | ---: | --- | --- |
| 100 ms | Hardware at 100 ms | 3,000 | 0 | 0 | 0 | 5 / 14 / 15 | 9 / 18 / 20 |
| 100 ms | CPU and working sets, each | 3,000 | 0 | 0 | 0 | 7 / 16 / 18 | 9 / 18 / 20 |
| 100 ms | Disk | 3,000 | 0 | 0 | 301 | 7 / 16 / 18 | 9 / 18 / 20 |
| 100 ms | Network | 3,000 | 0 | 0 | 3,000 | 9 / 17 / 19 | 9 / 18 / 20 |
| 100 ms | Dedicated memory | 0 | 3,000 | 0 | 0 | 9 / 17 / 19 | 109 / 118 / 120 |
| 100 ms | Engine at one second | 300 | 0 | 0 | 300 | 11 / 20 / 21 | 109 / 117 / 119 |
| 500 ms | Hardware at 100 ms | 3,000 | 0 | 0 | 0 | 6 / 14 / 15 | 7 / 16 / 20 |
| 500 ms | CPU and working sets, each | 600 | 0 | 0 | 0 | 10 / 18 / 19 | 11 / 20 / 21 |
| 500 ms | Disk | 600 | 0 | 0 | 84 | 10 / 18 / 19 | 11 / 20 / 21 |
| 500 ms | Network | 600 | 0 | 0 | 600 | 11 / 19 / 20 | 11 / 20 / 21 |
| 500 ms | Dedicated memory | 0 | 600 | 0 | 0 | 11 / 19 / 20 | 511 / 520 / 521 |
| 500 ms | Engine at one second | 300 | 0 | 0 | 300 | 11 / 20 / 20 | 511 / 519 / 521 |

At 100 ms the native reader saw 1,500 distinct completed device busy windows, covering 299,808 ms. At 500 ms the native reader saw 1,501 distinct completed device busy windows, covering 299,970 ms. Median duration was 200 ms. Neither engine activity nor device busy delivered 3,000 independent results. Every engine interval omitted at least one client row. Median denied network reads per scan were 99 at both cadences. A measured worker can have a valid result despite incomplete machine-wide coverage.

#### Worker fidelity

A 100 ms interval has one active job. At 500 ms, compare CPU time and both I/O directions with the sum of five logged bursts, and snapshots with the last active job. Grouped results cannot reconstruct the five individual winners. The global column requires both the job and the intended worker to rank first among all recorded applications. A larger unrelated process can lead in working-set bytes throughout the test. The controlled column compares only the two known workers. Disk and network additionally require exact counts by worker and direction. The GPU client list ranks individual processes on the selected adapter.

| Target | Stream | Correct controlled results | Global job and worker first | Absolute error p50 / p95 / p99 | Completion to delivery ms p50 / p95 / p99 |
| --- | --- | ---: | ---: | --- | --- |
| 100 ms | CPU | 2,995/3,000 | 1,773 | 0 / 15.625 / 31.250 ms | 67.8 / 76.8 / 80.5 |
| 100 ms | Working set | 3,000/3,000 | 0 | 0.008 / 0.012 / 0.012 MiB | 167.7 / 176.8 / 179.5 |
| 100 ms | Disk | 3,000/3,000 | 2,938 | 0 / 0 / 0 B | 67.8 / 76.8 / 80.5 |
| 100 ms | TCP hub | 3,000/3,000 | 2,999 | 0 / 0 / 0 B | 99.5 / 108.5 / 112.2 |
| 100 ms | Dedicated memory | 3,000/3,000 | — | 0 / 0 / 0 MiB | 190.7 / 201.0 / 204.2 |
| 500 ms | CPU | 577/600 | 335 | 15.625 / 46.875 / 62.500 ms | 272.9 / 470.1 / 476.4 |
| 500 ms | Working set | 600/600 | 0 | 0.012 / 0.012 / 0.012 MiB | 572.9 / 581.3 / 586.0 |
| 500 ms | Disk | 600/600 | 589 | 0 / 0 / 0 B | 272.9 / 470.1 / 476.4 |
| 500 ms | TCP hub | 600/600 | 599 | 0 / 0 / 0 B | 304.6 / 501.8 / 508.2 |
| 500 ms | Dedicated memory | 600/600 | — | 0 / 0 / 0 MiB | 596.6 / 605.3 / 610.8 |

CPU error sums the absolute errors of the two pulse workers. The worker's own CPU measurement covers the timed pulse. The recorder also charges process work between pulses, including freeing pages. At 500 ms six independent CPU totals tied and 17 other intervals tied in the recorder. No unequal CPU winners reversed. Memory error compares the two observed processes' byte difference to the allocated size. Disk latency starts at the end of the pulse containing the file operation. The TCP figures cover the hub only. Each matching job has another 128 KiB in the opposite direction at its peers.

At 100 ms all 3,000 bursts were bracketed by publications. The recorder tied the two workers on CPU five times, with no reversed winners. The last publication retained 3,000 process frames over 300,000 ms. After exit all 2,997 overlapping process frames agreed. Only 2,845 had comparable VRAM snapshots. Four more VRAM readings expired at the front between publications. Five-minute client retention under this load needs a larger budget. At 500 ms all 3,000 operations were bracketed by publications. The last publication retained 600 process frames over 300,000 ms. After exit, all 598 overlapping frames agreed, including 597 with dedicated memory and 598 overlapping an engine interval. The engine comparison counts overlapping process intervals, not distinct engine readings. The test compares the top three jobs, values and leaders plus retained worker lifetimes. It uses a fresh publication and a stalled reader. The isolated tray activation and Vulkan tests exercise different paths.

The first 100 ms trial completed the burst log but failed the post-exit comparison without identifying a stream. The revised check reports the affected stream, looks up the original client observation by its own bounds and counts expired client prefixes separately from changed or missing interior readings. No conclusion about the first failure follows from a later successful run.

#### Client storage under mixed load

Windows Clang headless Release 0.16.47 repeated the [100 ms trial](windows-mixed-100ms-0.16.47.csv.gz) on the same host. The 23 active VRAM clients exceeded the original estimate of 19. The old 65,536-value limit could retain only 2,849 full observations of 23 clients. The [revised budget](../architecture/0001-history-and-presentation.md) reserves 96,032 VRAM values and 16,384 one-second engine values. Combined 100 ms value storage fell from 2 MiB to 1.72 MiB per adapter and owner. Starting at 500 ms costs 556.5 KiB, up from 512 KiB. At 100 ms the engine store now fits about 54 clients per second over five minutes. Either ring can still evict older observations at higher client counts.

All 3,000 VRAM transitions arrived. The final publication after the drain retained 68,977 values in 2,999 snapshots spanning 299,808 ms. The first burst's snapshot at 10,108 ms was outside the cutoff of 10,113 ms. The last was at 310,017 ms. All 2,997 overlapping process frames matched after exit, with 2,996 VRAM and 2,997 engine comparisons and zero additional client evictions. The process ring retained 300,000 ms.

No hardware or process deadlines were missed. Process publication p50 / p95 / p99 was 9 / 18 / 20 ms. All 3,000 VRAM results needed a second process scan, with delivery at 109 / 118 / 120 ms. CPU identified the active worker 2,998 times with two ties. RAM, disk, TCP hub and VRAM matched all 3,000 controlled comparisons. Disk coverage was partial 298 times, network coverage on every scan and engine coverage on all 300 one-second observations. There were 1,501 distinct device busy windows.

Synthetic append and two-publication checks retained all 96,000 values at 100 ms and all 19,200 at 500 ms for 32 clients. One run took 1,906 and 522 µs respectively. The 19-client cases took 1,789 and 485 µs. A 48-observation burst of 2,048 clients forced early wrap with the new limits. Both held readers stayed valid.

### Following an exited worker through tray reopen

Windows Clang Release 0.16.50, 2026-12-16 on build 26200. Two private desktops ran concurrently with default settings, real Vulkan presentation and a simulated Explorer icon callback. An SDL click pinned the timeline after 24 seconds. Native tray notifications hid the window at 27 seconds and reopened it at 302 seconds. The trials ended at 310 seconds. Both jobs and all six monitored workers exited after hiding. On reopening, the test required the original lifetime references to remain in history and to be absent from the latest live samples.

The test reads the real pin and checks that point plus the centers of the preceding and following process intervals. It calls the same hover, point and range queries used by the desktop. It does not automate every contributor panel or inspect the final pixels. The CPU and RAM checks compare both jobs and the busiest worker inside the winning job. The disk and network checks require the correct worker, direction, point rate and full-interval byte count. They use independent all-device time bounds. The VRAM check requires the same adapter snapshot for hover, pin and a one-millisecond selection at its own timestamp, with a 64 MiB difference between the two known clients. Working sets and VRAM describe the preceding pulse. Other applications can rank above both controlled jobs.

[Timestamped worker logs and selection checks](windows-reopen-0.16.50.csv.gz) include trigger times, PIDs, QPC and GPU timestamps. Each resource column identifies the queried millisecond and result beside its triggering pulse. Blank cells were outside the three checked times. The desktop fixture sends one burst per new process publication. The [full cadence trial](#scheduled-bursts-over-five-minutes) separately sends five bursts per 500 ms interval.

Both 310-second runs retained 300,000 ms of CPU coverage. At 100 ms the restored pin was at 21,758 ms. At 500 ms it was at 21,759 ms. All five checks passed at each pin and both neighbors. The workers completed all 259 and 52 bursts with a following trigger before that trigger arrived. Each trial had one additional burst before hiding. The windows submitted 2,804 and 2,782 frames before hiding, then 78 and 79 after reopening. Each pulse worker accounted for 62.5 ms of observed CPU at the pin.

The shorter 15-second controls used 32 ms pulses. All three 100 ms runs passed. At 500 ms the first two runs missed the CPU worker at the pin. The pulse worker logged only 15.625 ms in both cases. In the second run the job led 31.250 to 15.625 ms, but hover and selection named its D3D11 worker. The original probes did not log both workers’ individual recorder values, so the exact cause remains unproven. The third pair logged individual CPU values and required a strict lead over the closest peer. Both passed. The longer runs used 64 ms pulses to separate the CPU worker from the helper. Success with longer pulses does not resolve the short-pulse failures.

Build both probes as in the [cost comparison](#windows-monitoring-costs-at-both-process-cadences). Run `python tools/windowsHistory.py build/windows-clang-release/procglass_windows_history_probe.exe 100 build/pin.csv --desktop build/windows-clang-release/procglass_windows_scrub_probe.exe --pulse-ms 64`. Repeat with 500 and a new filename. For the shorter control use `--quick --pulse-ms 32`. The app and controller use private pipes for the workload triggers. No system input, elevation, trace or saved preference changes are needed.

On 0.16.53 a [repeat of the 32 ms controls](windows-reopen-0.16.53.csv.gz) passed with both private desktops running concurrently. At 100 ms the app triggered 81 bursts and restored a pin at 4,749 ms. At 500 ms it triggered 17 and restored a pin at 4,757 ms. Both recorded 31.25 ms of CPU for the expected worker in the pinned interval. All five checks passed there and in each neighboring interval. The test rejects a CPU tie even if the stable display order selects the expected worker.

### Windows monitoring costs at both process cadences

Windows Clang Release 0.16.49 on the host above, 2026-12-16. Keep **500 ms by default** for resident monitoring. In the two runs the idle tray averaged 31.8 CPU ms/s and 43.9 MiB of private memory at 500 ms, compared with 55.9 CPU ms/s and 76.7 MiB at 100 ms. The two 100 ms CPU readings were 77.16 and 34.72 ms/s. The memory difference was more consistent. Use the faster setting to separate adjacent 100 ms bursts that a 500 ms scan combines. Switching back keeps the larger history capacity until restart.

[Raw results](windows-costs-0.16.49.csv) contain both passes, elapsed times, working sets, private memory, recorder timer wakes, scan rates, frame submissions and observed engine windows. Triples below give the two-run mean during **idle / build / mixed** work. The last column gives both wall times. Two passes are too few to establish a build slowdown.

| Mode | Process ms | CPU ms/s | Private MiB | Timer wakes/s | Busiest engine % | Build seconds |
| --- | ---: | --- | --- | --- | --- | --- |
| Absent | — | — | — | — | — | 12.81, 12.10 |
| Sampler | 500 | 29.3 / 37.4 / 26.4 | 40.9 / 41.5 / 41.5 | 10.1 / 10.2 / 10.1 | — | 12.03, 12.69 |
| Sampler | 100 | 38.1 / 53.0 / 45.9 | 73.9 / 74.4 / 74.4 | 10.3 / 10.1 / 10.4 | — | 12.55, 12.80 |
| Tray before opening | 500 | 31.8 / 31.0 / 32.0 | 43.9 / 44.2 / 44.2 | 12.3 / 10.9 / 13.0 | — | 11.99, 13.13 |
| Tray before opening | 100 | 55.9 / 62.2 / 49.2 | 76.7 / 77.2 / 77.2 | 12.0 / 11.6 / 12.3 | — | 12.00, 13.37 |
| Tray after hiding | 500 | 46.2 / 44.4 / 47.5 | 92.5 / 93.1 / 93.3 | 12.9 / 11.3 / 13.2 | — | 12.13, 13.01 |
| Tray after hiding | 100 | 44.3 / 50.2 / 45.9 | 161.9 / 161.9 / 161.9 | 11.8 / 11.2 / 12.6 | — | 12.52, 12.28 |
| Visible | 500 | 63.1 / 166.1 / 76.6 | 205.3 / 205.6 / 205.6 | 12.9 / 11.0 / 14.0 | 5.2 / 5.4 / 5.4 | 13.67, 13.26 |
| Visible | 100 | 83.6 / 206.0 / 110.9 | 269.4 / 270.0 / 270.0 | 11.6 / 11.7 / 13.0 | 6.5 / 6.0 / 9.1 | 12.78, 13.32 |
| Scrubbing | 500 | 81.6 / 145.4 / 126.2 | 204.6 / 204.9 / 205.0 | 13.0 / 11.3 / 13.3 | 5.8 / 6.0 / 7.2 | 13.23, 12.91 |
| Scrubbing | 100 | 113.8 / 180.3 / 118.6 | 269.6 / 270.5 / 270.7 | 11.3 / 11.3 / 12.2 | 4.4 / 6.6 / 6.0 | 13.67, 12.79 |

The sampler made its first full reader copy after the mixed run. At 500 ms private memory rose from 41.28 to 52.42 MiB in the first run and from 41.68 to 52.64 MiB in the second. At 100 ms it rose from 74.37 to 118.28 MiB and from 74.47 to 118.15 MiB. The tray and desktop figures already include the readers used by those modes. These short measurements include reserved capacity and only the history accumulated so far. The [five-minute trials](#scheduled-bursts-over-five-minutes) separately measure retention. Allocation instrumentation was off.

All background runs submitted zero frames. Both Vulkan modes submitted 119.6–120.1 frames/s. The renderer released the swapchain when hidden. The GPU column measures this process on adapter 0, weighted by overlap with completed positive WDDM busiest-engine windows. Missing or zero-only client lists have no positive rows to average. A dash means unavailable. These one-second observations can lag the workload. They cannot establish total board load or physical display presentation. Timer wakes count recorder waitable timer expirations, including early wakes. Total scheduler wakeups were unavailable.

Build `procglass_windows_scrub_probe` and `procglass_windows_history_probe` under `windows-clang-release`. From the repository root run `python tools/windowsCosts.py build/windows-clang-release/procglass_windows_scrub_probe.exe build/windows-clang-release/procglass_windows_history_probe.exe build/costs-forward`. Repeat with a fresh output directory and `--reverse`. Each mode runs in a new process with a 100 ms hardware target and five-minute capacity. The private desktop uses default preferences, simulated Explorer notifications and real tray drawing. The hidden trial first shows a window for three seconds and requires a submitted frame. Scrubbing generates in-process mouse motion at 30 Hz.

After 12 seconds of warm-up, measure eight idle seconds, a clean eight-way build of `procglass_windows` and `procglass_presentation` in a dedicated Windows Clang headless Release tree, then eight seconds of mixed work after two seconds of warm-up. The mixed workload alternates 40 active bursts with idle intervals, one step every 100 ms. Each active burst combines a 32 ms CPU task, 48 MiB of touched memory, a 256 KiB direct transfer, a 128 KiB IPv4 loopback TCP transfer and a 64 MiB D3D11 allocation. Desktop observations end at the next recorder notification. Configuration and job startup are outside the timed windows. The absent case uses the same workload without a ProcGlass instance.

### Native allocation checks

Windows Clang headless Release 0.16.52, 2026-12-16 on build 26200. Build the opt-in `procglass_sampler_probe` target. Run `procglass_sampler_probe.exe --steady 100` and `procglass_sampler_probe.exe --steady 500` together for 40 seconds without builds. The recorder samples hardware every 100 ms and publishes both hardware and contributor history into a retained reader. After ten seconds of warm-up the probe counts intervals preceded by at least two seconds with the same ordered set of process lifetimes, continuous scans, no exit rows, no missed processes and no omissions. A stable process set can still change its use of GPU engines.

The counter covers ordinary C++ `new` and `new[]` across all probe threads. OS and driver allocations, direct C heap calls and over-aligned allocations are outside the counter. This is separate from cost measurement. The first two pairs counted allocations. The next four also used [CaptureStackBackTrace](https://learn.microsoft.com/en-us/windows/win32/debug/capturestackbacktrace) with a 32,768-entry log of six return addresses per allocation. Counting continues if the log fills. Resolve the first eight reported failures with `llvm-symbolizer --relative-address -e PATH_TO_EXE RVA` from the exact same build.

Across six pairs, two of 1,247 stable intervals at 100 ms and one of 235 at 500 ms allocated two buffers each. The first occurrence at 19,014 ms predates the call-site log. In the last pair, both probes allocated 32 and 64 bytes at 14,006 and 14,007 ms. Both stacks went through `Engines::finish` while appending active WDDM clients. Both had 254 live processes. The probes returned failure for those runs. A stable process set alone did not prevent growth of the active-client vectors.

#### Reserving space for active clients

Windows Clang headless Release 0.16.53 repeated three pairs with call-site logging. Across [all nine pairs](windows-allocations-0.16.53.csv), the first six precede the fix and the last three include it. The table counts only stable intervals. The other intervals still included process discovery and capacity changes, with 19,190 allocations at 100 ms and 4,061 at 500 ms over the three new runs.

| Period | Stable intervals before | Allocations before | Stable intervals after | Allocations after |
| --- | ---: | ---: | ---: | ---: |
| 100 ms | 1,247 | 4 | 643 | 0 |
| 500 ms | 235 | 2 | 126 | 0 |

A regression test warms 2,049 known engine instances with only one active worker, then makes all workers active without changing their identities. Activity, dedicated memory, lifetime joining and publication allocated 33 ordinary C++ buffers before the change and zero afterward. Both client lists keep 2,048 workers and count the overflow. Each matched adapter reserves two 32 KiB buffers at startup, and all matched adapters share one 32 KiB lifetime join buffer. That is 96 KiB of reserved capacity on this machine. Unmatched slots reserve nothing. These buffers do not change the retained history limits.

Separate display-free checks after 80 warm-up steps recorded zero ordinary C++ allocations on the test thread for 40 tray icon and tooltip updates and 40 hovered timeline redraws with all six charts changing. ImGui also allocated zero draw buffers over those redraws. The tests omit Explorer and Vulkan. They cannot establish zero allocations inside a driver or across a change in process or counter inventory.

#### Desktop cost after reserving WDDM buffers

One Windows Clang Release 0.16.53 pass repeated the [same workload](#windows-monitoring-costs-at-both-process-cadences) in forward order. A repository check overlapped the 100 ms sampler warm-up, so both sampler trials ran again in isolation. [Raw readings](windows-costs-0.16.53.csv) include both sets, resident memory, per-process engine windows, frame submissions and exact observation durations. The table uses the isolated sampler repeat. Triples give **idle / build / mixed** readings. The absent build took 12.714 seconds.

| Mode | Process ms | CPU ms/s | Private MiB | Timer wakes/s | Build seconds |
| --- | ---: | --- | --- | --- | ---: |
| Sampler | 500 | 25.4 / 31.1 / 25.4 | 40.7 / 41.3 / 41.3 | 10.1 / 10.0 / 10.1 | 12.039 |
| Sampler | 100 | 31.2 / 59.2 / 35.2 | 73.5 / 74.1 / 74.1 | 10.1 / 10.0 / 10.2 | 12.941 |
| Tray before opening | 500 | 15.4 / 21.1 / 9.7 | 43.8 / 44.3 / 44.3 | 13.8 / 11.5 / 12.4 | 12.523 |
| Tray before opening | 100 | 46.3 / 49.2 / 50.2 | 76.4 / 77.0 / 77.0 | 11.5 / 11.0 / 10.7 | 12.626 |
| Tray after hiding | 500 | 36.7 / 50.8 / 42.4 | 94.5 / 94.5 / 94.7 | 13.0 / 11.0 / 14.2 | 12.275 |
| Tray after hiding | 100 | 48.2 / 74.3 / 48.2 | 162.1 / 162.0 / 162.0 | 12.2 / 11.5 / 12.0 | 12.146 |
| Visible | 500 | 68.4 / 53.7 / 117.2 | 204.6 / 204.9 / 204.9 | 11.9 / 11.3 / 14.4 | 12.763 |
| Visible | 100 | 86.8 / 87.2 / 133.1 | 268.7 / 269.2 / 269.5 | 11.2 / 12.1 / 13.2 | 12.886 |
| Scrubbing | 500 | 92.6 / 78.2 / 133.1 | 206.1 / 206.1 / 206.1 | 12.1 / 11.8 / 13.1 | 12.765 |
| Scrubbing | 100 | 119.1 / 110.7 / 139.0 | 270.1 / 270.5 / 271.1 | 12.0 / 11.4 / 12.0 | 12.688 |

At 500 and 100 ms respectively, the idle tray used 43.8 and 76.4 MiB before opening, compared with two-run means of 43.9 and 76.7 MiB on 0.16.49. The sampler with its first full reader used 52.43 and 118.1 MiB. Process churn and the variation between runs exceed the size of the new reservation. The repeat measures the overall cost of this revision. It cannot isolate a CPU change from reserving the buffers. The default stays at 500 ms.

### CPU cycles during short process bursts

Windows 11 Pro x64 build 26200, Windows Clang headless Release 0.16.54, 2026-12-16 on the host above. The x64 [process snapshot layout](https://raw.githubusercontent.com/winsiderss/systeminformer/master/phnt/include/ntexapi.h) places cumulative thread cycles at offset 24. This field is reserved in the public SDK declaration. Check it against [QueryProcessCycleTime](https://learn.microsoft.com/en-us/windows/win32/api/realtimeapiset/nf-realtimeapiset-queryprocesscycletime) on held handles, matching PID and creation time at each step. [GetProcessTimes](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocesstimes) and the existing user and kernel counters provide CPU time. Keep cycles separate. A cycle count alone cannot establish elapsed CPU seconds across processors and clock rates.

Run `procglass_windows_process_test.exe --cycles 100` and `procglass_windows_process_test.exe --cycles 500` concurrently twice. Each fixture starts two independent single-threaded workers. Each takes a turn spinning for 2, 8, 16 and 32 ms of elapsed time. The ninth interval leaves both waiting. QPC brackets the request, completion notification and subsequent snapshot, when the workers are asleep. The [four logs](windows-process-cycles-0.16.54.csv) include both workers’ CPU time deltas in 100 ns units, cycle deltas and reference deltas.

| Process target | Active bursts | CPU time ties at 2 / 8 / 16 / 32 ms | Correct cycle winners | Both idle and zero |
| --- | ---: | --- | ---: | ---: |
| 100 ms | 160 | 34 / 13 / 0 / 0 | 160 | 20/20 |
| 500 ms | 80 | 19 / 15 / 0 / 0 | 80 | 10/10 |

Every raw cycle value agreed with its held-handle reference, including the baselines. All 81 tied CPU readings had a unique cycle winner. These tests qualify a separate indication of activity for this build. They do not address whether a rendering helper used more cycles in a mixed workload, and they provide no evidence that one cycle always represents a fixed amount of time.

### CPU cycles under mixed load

Windows Clang headless Release 0.16.57 on Windows 11 Pro x64 build 26200. Repeat the [five-minute workload](#scheduled-bursts-over-five-minutes) separately at each cadence. The reader opens one handle per pulse worker, checks its creation time and reads its cumulative cycles after each publication, before issuing another command. The reader releases these handles before checking the post-exit publication. The recorder uses the system snapshot for live processes. Both comparisons include work between pulses, including freeing pages.

[100 ms recording](windows-mixed-100ms-0.16.57.csv.gz) · [500 ms recording](windows-mixed-500ms-0.16.57.csv.gz). Each log adds the pulse worker’s recorded delta, cumulative reference, recorded job total and a partial-coverage flag for cycles. Leader bit 4 indicates the top job across the machine and its expected worker. Bit 5 checks whether the expected worker leads its job without a tie in hover, point and full-interval selection, with matching totals for point and interval. The controlled comparison also requires the higher-ranked of the two jobs to contain the winning reference worker. At 500 ms use the reference totals over five bursts.

| Target | Exact reference pairs | Correct controlled job and worker | First across machine | Unique cycle leaders on CPU time ties | Completion to delivery ms p50 / p95 / p99 |
| --- | ---: | ---: | ---: | ---: | --- |
| 100 ms | 3,000/3,000 | 3,000/3,000 | 2,566 | 4/4 | 67.7 / 77.1 / 79.5 |
| 500 ms | 600/600 | 600/600 | 475 | 39/39 | 272.8 / 469.5 / 476.5 |

Both recordings bracketed all 3,000 bursts between publications. Every controlled cycle ranking matched the active job at 100 ms and the job with three of the five bursts at 500 ms. CPU time agreed on 2,996 and 561 selections respectively. One and six reference CPU-time comparisons tied, with three and 33 additional recorder ties. No unequal CPU-time winners were reversed. A cycle winner provides separate evidence of activity. It cannot settle an exact CPU-time tie.

At 100 and 500 ms respectively, every scheduled process scan arrived before the next deadline. Observation offset p50 / p95 / p99 was 8 / 16 / 18 and 10 / 18 / 19 ms. Delivery offset was 9 / 18 / 20 and 11 / 20 / 21 ms. The cycle lists flagged partial coverage on 23 and seven scans. These flags are lower bounds for 0.16.57 because they miss lifetimes that vanished without a final row. Both pulse workers were present throughout.

Each run retained 300,000 ms. After exit, a second publication matched all 2,996 and 598 overlapping process scans, including the raw cycle count of each retained worker, both job totals over the surviving span and their busiest members. There were 2,996 and 597 comparable VRAM observations. All controlled working set, disk, TCP and VRAM comparisons matched at both cadences. VRAM still arrived one scan late. The 1,487 and 1,483 device busy windows covered 297,135 and 296,469 ms. The 300 one-second engine observations per run all had partial coverage. Neither GPU stream met the 100 ms goal.

### Coverage after worker exit

Windows 11 Pro x64 build 26200, Windows Clang headless Release 0.16.59. The [100 ms](windows-mixed-100ms-0.16.59.csv.gz) and [500 ms](windows-mixed-500ms-0.16.59.csv.gz) repeats use the same [mixed jobs](#cpu-cycles-under-mixed-load). Count a missing endpoint even when the lifetime has no final row. The logs add missing CPU-time and cycle counts and omitted process records. Each process interval covers the union of lifetimes seen in the two scans. A worker born and gone between scans can escape both.

All 3,000 hardware publications bracketed their respective bursts in each recording. The hardware row applies separately to machine CPU, physical memory, disk, interface and total VRAM. All scheduled samples in the table arrived, with no missed deadlines. The VRAM snapshots became queryable one process interval later. Partial coverage is independent of lateness. Offsets in milliseconds are p50 / p95 / p99 relative to the deadline.

| Process target | Stream | On time | Late | Partial | Observation offset | Delivery offset |
| --- | --- | ---: | ---: | ---: | --- | --- |
| 100 ms | Hardware | 3,000 | 0 | 0 | 6 / 14 / 15 | 10 / 18 / 20 |
| 100 ms | CPU time and cycles, each | 3,000 | 0 | 16 | 8 / 16 / 18 | 10 / 18 / 20 |
| 100 ms | Working set and disk, each | 3,000 | 0 | 97 | 8 / 16 / 18 | 10 / 18 / 20 |
| 100 ms | All-interface network | 3,000 | 0 | 3,000 | 9 / 18 / 19 | 10 / 18 / 20 |
| 100 ms | Dedicated memory | 0 | 3,000 | 0 | 10 / 18 / 20 | 110 / 118 / 120 |
| 100 ms | One-second engines | 300 | 0 | 300 | 12 / 20 / 21 | 109 / 117 / 119 |
| 500 ms | Hardware | 3,000 | 0 | 0 | 6 / 14 / 15 | 7 / 16 / 20 |
| 500 ms | CPU time and cycles, each | 600 | 0 | 13 | 10 / 18 / 20 | 12 / 20 / 22 |
| 500 ms | Working set and disk, each | 600 | 0 | 43 | 10 / 18 / 20 | 12 / 20 / 22 |
| 500 ms | All-interface network | 600 | 0 | 600 | 11 / 20 / 22 | 12 / 20 / 22 |
| 500 ms | Dedicated memory | 0 | 600 | 0 | 11 / 20 / 22 | 512 / 520 / 522 |
| 500 ms | One-second engines | 300 | 0 | 300 | 11 / 19 / 22 | 512 / 520 / 522 |

The two runs each retained 300,000 ms of process history. All 2,996 and 598 surviving frames matched after exit. The final VRAM rings held 3,000 and 600 snapshots spanning 299,905 and 299,502 ms between first and last points. No extra VRAM or engine records expired through client capacity. Busy time had 1,488 and 1,487 distinct windows, typically 200 ms, covering 297,387 and 297,268 ms. The GPU activity target remains open.

| Stream | Controlled matches at 100 / 500 ms | Absolute error p50 / p95 / p99 at 100 ms | At 500 ms | Completion to delivery ms at 100 ms | At 500 ms |
| --- | --- | --- | --- | --- | --- |
| CPU time vs timed pulses | 2,999 / 563 | 0 / 15.625 / 31.250 ms | 15.625 / 46.875 / 62.500 ms | 67.7 / 77.2 / 80.3 | 273.5 / 469.2 / 476.3 |
| Cycles vs whole-process references | 3,000 / 600 | 0 / 0 / 0 cycles | 0 / 0 / 0 cycles | 67.7 / 77.2 / 80.3 | 273.5 / 469.2 / 476.3 |
| Working set | 3,000 / 600 | 0 / .004 / .004 MiB | .004 / .004 / .016 MiB | 167.7 / 176.7 / 180.0 | 573.4 / 582.0 / 587.8 |
| Disk read and write | 3,000 / 600 | 0 / 0 / 0 B | 0 / 0 / 0 B | 67.7 / 77.2 / 80.3 | 273.5 / 469.2 / 476.3 |
| TCP hub receive and send | 3,000 / 600 | 0 / 0 / 0 B | 0 / 0 / 0 B | 99.4 / 108.8 / 111.9 | 305.1 / 500.9 / 507.8 |
| Dedicated memory | 3,000 / 600 | 0 / 0 / 0 MiB | 0 / 0 / 0 MiB | 187.7 / 199.1 / 202.6 | 597.2 / 606.1 / 611.8 |

The cycle readings matched both held handles exactly. The correct controlled job and worker led every cycle comparison in hover, point and range queries. They also led the machine in 2,791 and 526 intervals. Background processes led working-set rankings throughout. Network queries encountered 99–102 denied lifetimes per scan. Additional missing network lifetimes affected 93 and 37 scans.

At 112,200 ms in the fast run both workers recorded 15.625 ms of CPU time. The active worker used 103,502,520 cycles versus 7,867,200 for its peer. The 500 ms comparison had ten pulse-log ties, 25 additional recorder ties and two reversed pairs. At 27,000 ms, timed pulses totaled 62.5 and 93.75 ms, whereas process scans yielded 109.375 and 93.75 ms. At 161,500 ms the respective pairs were 78.125 and 62.5 ms versus 78.125 and 93.75 ms. The timed log excludes work between pulses. These measurements alone cannot identify the cause of the differences.

The [310-second desktop trials](windows-reopen-0.16.59.csv.gz) repeated the [private desktop procedure](#following-an-exited-worker-through-tray-reopen) using 32 ms pulses in Windows Clang Release. At 100 and 500 ms respectively, the app issued 261 and 53 triggers. Every burst with a following trigger finished before it. The simulated shell reopened the real Vulkan windows with 300,000 ms of CPU coverage and restored pins at 21,757 and 21,761 ms. Both pinned workers recorded 31.25 ms of CPU time. The closest peer at 500 ms had 15.625 ms. All six CPU-time, cycle, working-set, disk, TCP and dedicated-memory checks passed at each pin and both neighbors. The test verifies the retained lifetime and desktop queries, without automating Explorer.

A [40-second stable-load check](#native-allocation-checks) on this revision counted zero ordinary C++ allocations during 163 qualifying 100 ms and 29 qualifying 500 ms intervals, including publication. The 137 and 31 other post-warm-up intervals counted 6,253 and 1,750 allocations respectively. Process churn remains outside the stable-load claim. The separate tray test includes transitions from positive to zero reported CPU time with a positive cycle count.

### Cost with process cycle history

Windows Clang Release 0.16.59 on the same host. A [reverse-order pass](windows-costs-0.16.59.csv) repeated the [R-005 workload](#windows-monitoring-costs-at-both-process-cadences) with hardware set to 100 ms and no competing probes. The clean parallel build took 12.126 seconds with ProcGlass absent. Triples show idle / build / mixed observations. Timer wakes cover only the recorder timer. Other scheduler wakeups were unavailable. GPU percentages use ProcGlass’s busiest WDDM engine over the available one-second observations. A dash means there was no engine observation.

| Mode | Process ms | CPU ms/s | Private MiB | Timer wakes/s | GPU % | Build seconds |
| --- | ---: | --- | --- | --- | --- | ---: |
| Sampler | 500 | 13.7 / 7.8 / 5.9 | 41.0 / 41.5 / 41.5 | 10.2 / 9.9 / 10.1 | — | 11.967 |
| Sampler | 100 | 23.4 / 38.7 / 46.9 | 74.0 / 74.5 / 74.5 | 10.1 / 10.1 / 10.7 | — | 12.124 |
| Tray before opening | 500 | 30.9 / 31.3 / 27.0 | 43.8 / 44.3 / 44.3 | 12.0 / 10.8 / 14.1 | — | 11.972 |
| Tray before opening | 100 | 65.6 / 63.5 / 66.4 | 76.9 / 77.5 / 77.5 | 11.7 / 11.1 / 11.4 | — | 12.272 |
| Tray after hiding | 500 | 9.6 / 20.7 / 15.4 | 93.5 / 94.0 / 94.1 | 13.0 / 11.6 / 12.0 | — | 12.029 |
| Tray after hiding | 100 | 42.4 / 64.8 / 48.2 | 162.7 / 162.6 / 162.6 | 13.6 / 11.1 / 13.5 | — | 12.251 |
| Visible | 500 | 106.1 / 76.4 / 59.8 | 204.7 / 205.6 / 205.7 | 12.1 / 11.5 / 12.7 | 5.7 / 5.6 / 7.8 | 13.000 |
| Visible | 100 | 117.2 / 101.8 / 75.2 | 269.9 / 270.6 / 270.6 | 11.9 / 11.1 / 13.2 | 6.1 / 6.1 / 8.4 | 12.894 |
| Scrubbing | 500 | 106.1 / 55.4 / 70.3 | 204.7 / 205.2 / 205.2 | 12.6 / 11.6 / 12.8 | 5.8 / 5.7 / 7.0 | 12.661 |
| Scrubbing | 100 | 134.8 / 110.1 / 127.3 | 270.2 / 270.9 / 270.9 | 10.9 / 11.4 / 11.5 | 6.8 / 6.7 / 12.1 | 13.189 |

After first publication the sampler used 52.61 MiB at 500 ms and 118.31 MiB at 100 ms, compared with [52.43 and 118.1 MiB on 0.16.53](#desktop-cost-after-reserving-wddm-buffers). Unopened idle tray private memory rose from 43.77 to 76.94 MiB when switching from 500 to 100 ms in separate launches. Idle CPU cost was 30.9 versus 65.6 ms/s. All visible trials submitted about 120 frames/s. The range of build times and run-to-run CPU variation limit any claim about the incremental cost of cycle accounting. Keep 500 ms as the default for resident monitoring and offer 100 ms for resolving adjacent bursts.

### Whole-process CPU time and controlled jobs

Windows Clang headless Release 0.16.60, build 26200. The [100 ms](windows-mixed-100ms-0.16.60.csv.gz) and [500 ms](windows-mixed-500ms-0.16.60.csv.gz) runs checked [the mixed workload](#scheduled-bursts-over-five-minutes) with an additional independent reading of CPU time on the same held handles as the cycle reference. The controller took the readings between bursts. Both jobs’ whole-process CPU-time deltas matched exactly on all 3,000 and 600 scans. The 100 ms run had six whole-process ties. At 500 ms there were 38 whole-process ties, and twice the worker with two pulses recorded more CPU time than the worker with three. These counters include activity outside the timed pulse. The comparison cannot retroactively resolve the two reversed pairs from 0.16.59.

The new selection masks cover CPU time, working sets, disk and network in bits 0–3. Require the active job to lead its controlled peer in point and range queries and the expected worker to lead its job without a tie in both queries and hover. For 500 ms, compare the job with three of the five pulses with its peer. For the working set, check the last active job on the next scan. The logs include whole-process time references, total job CPU ticks and the largest individual CPU count in the same job other than the pulse worker.

| Period | Correct CPU job and worker | Job ties | Other job higher | Worker ties within a winning job | Another worker higher | Correct cycles, working set, disk and network, each |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 2,966/3,000 | 25 | 0 | 8 | 1 | 3,000/3,000 |
| 500 ms | 495/600 | 63 | 42 | 0 | 0 | 600/600 |

An independent sum of the 100 ns counts caught a rounding error. At 500 ms the old rankings broke 19 exact job ties, nine in favor of the active job and ten in favor of its peer. The table excludes all 19 false leads. The analysis script reports them separately. Counting the selection flags alone would have given the active job 504 wins.

Both recordings bracketed every pulse and retained 300,000 ms. Process delivery p50 / p95 / p99 was 9 / 18 / 20 ms at 100 ms and 12 / 20 / 22 ms at 500 ms. There were 21 and 15 partial CPU and cycle scans, 123 and 58 partial working-set and disk scans, and partial network coverage throughout. No hardware or process deadlines were missed. Every controlled dedicated-memory difference matched. After worker exit, all 2,996 and 598 surviving process frames passed the comparisons. Device busy time still used about 200 ms per observation and all 300 one-second engine observations in each trial were partial.

### Job ranking after the CPU tie fix

Windows 11 Pro x64 build 26200, Windows Clang headless Release 0.16.61. Repeat the [whole-process comparison](#whole-process-cpu-time-and-controlled-jobs) with the [500 ms](windows-mixed-500ms-0.16.61.csv.gz) trial first and [100 ms](windows-mixed-100ms-0.16.61.csv.gz) second. The revised ranking restores 100 ns units before summing process time for selections. Hover compares job rates at the same precision. A regression test compares one worker with three quanta against two workers with one and two quanta in a 499 ms scan. It also checks a one-tick lead.

Both process CPU-time and cycle deltas matched every independent whole-process reference pair. Neither run produced a false lead on either side of a job tie. The table counts a CPU-time win only when the expected job and worker both led uniquely. Counts for the two pulse workers alone exclude their siblings and parent. At 500 ms the expected job is the one with three of the five pulses.

| Check | 100 ms | 500 ms |
| --- | ---: | ---: |
| Pulse worker alone higher by CPU time | 2,998/3,000 | 579/600 |
| CPU time, expected job and worker | 2,966/3,000 | 537/600 |
| CPU time, equal job totals | 27 | 46 |
| CPU time, other job higher | 0 | 17 |
| CPU time, workers tied inside winning job | 7 | 0 |
| CPU cycles, expected job and worker | 3,000/3,000 | 600/600 |
| Working set, disk and TCP, expected job and worker per stream | 3,000/3,000 | 600/600 |
| Exact disk bytes in both directions for both workers | 2,999/3,000 | 600/600 |
| Exact TCP hub bytes in both directions for both jobs | 3,000/3,000 | 600/600 |
| Expected dedicated-memory leader | 3,000/3,000 | 600/600 |

At the first 100 ms deadline after warm-up, the scan from 10,016 to 10,105 ms recorded 266,240 bytes written by A. The fixture logged 262,144 bytes. The worker and direction agreed. The extra 4,096 bytes are unexplained. The process counter covers all disks and cannot identify the responsible file or device. At 500 ms, timed pulse logs and whole-process CPU time differed in direction at 194,000 and 287,500 ms. At both deadlines the independently queried CPU-time counters agreed with the recorder. Timed pulses exclude work outside the pulse. Cycle counts remain a separate measurement.

All 3,000 hardware deadlines after warm-up were met in each run, as were all 3,000 and 600 process deadlines. Entries below give p50 / p95 / p99 in milliseconds. Delivery measures the delay from the scheduled deadline to the reader’s own publication. Pulse latency starts at the end of the relevant worker operation. The [report script](../../tools/windowsHistoryReport.py) also prints the observation offsets, absolute errors and machine-wide winners.

| Stream | Partial at 100 / 500 ms | Delivery at 100 ms | Delivery at 500 ms | Pulse latency at 100 ms | Pulse latency at 500 ms |
| --- | ---: | --- | --- | --- | --- |
| CPU, RAM, disk, interface and VRAM hardware totals | 0 / 0 | 9 / 18 / 20 | 7 / 15 / 20 | — | — |
| Process CPU time and cycles, each | 20 / 14 | 9 / 18 / 20 | 12 / 20 / 22 | 67.7 / 76.9 / 80.8 | 273.3 / 469.2 / 475.9 |
| Working set | 93 / 43 | 9 / 18 / 20 | 12 / 20 / 22 | 167.6 / 176.9 / 179.9 | 573.1 / 581.6 / 585.6 |
| All-disk charges | 93 / 43 | 9 / 18 / 20 | 12 / 20 / 22 | 67.7 / 76.9 / 80.8 | 273.3 / 469.2 / 475.9 |
| All-interface charges | 3,000 / 600 | 9 / 18 / 20 | 12 / 20 / 22 | 99.3 / 108.6 / 112.5 | 304.9 / 500.8 / 507.6 |
| Dedicated memory | 0 / 0 | 109 / 118 / 120 | 512 / 520 / 522 | 187.3 / 197.6 / 201.6 | 596.8 / 605.3 / 607.5 |
| One-second engines | 300 / 300 | 109 / 117 / 119 | 512 / 519 / 522 | — | — |

All dedicated-memory snapshots arrived one process scan late. The 1,495 and 1,496 device busy windows covered 298,704 and 298,895 ms. Their median duration was 200 ms. Each recording retained 300,000 ms of process history. All 2,997 and 598 overlapping frames agreed after exit. The [short Vulkan controls](#following-an-exited-worker-through-tray-reopen) at 32 ms passed all six checks at the restored pins of 4,761 and 4,756 ms and both adjacent scans. The full-duration reopen and R-005 costs above were measured on 0.16.59 before the tie fix.

### Independent WDDM polling

Windows 11 Pro x64 build 26200, Clang headless Release 0.16.62, RTX 3080 Ti. Previously the recording thread finished both Windows GPU counter queries before notifying the desktop. An unresponsive query could delay the current publication and every subsequent process scan. One worker now owns a single request. It wakes at most once per process scan with VRAM enabled or once per second with engines alone. Its process keys occupy 32 KiB at capacity, in addition to the worker thread and existing counter buffers. Only a matched adapter enables this worker. There is no new timer. The worker must return before shutdown can finish. Hardware polling, including NVML, remains synchronous.

At both cadences the [controlled test](../../tests/WindowsGpuClientsTest.cpp) held an engine read across the next scan, reused the input process key and verified the original key on the worker. The completed memory snapshot remained available. The missed engine interval became unavailable, and the next query established a baseline. Holding a memory read across four more scans produced one unavailable marker and no queued polls. A generation change rejected a completed old reply. These tests hold the reader in code and do not simulate driver-wide locks.

Repeat the [resident allocation trial](#resident-dedicated-memory-snapshots) with the same commands. All 40 fast and ten normal transitions identified the expected worker with exactly 64 MiB more dedicated memory. The reader recovered 42 and 12 snapshots after exit. With both `procglass_sampler_probe --steady 100` and `--steady 500` running, the 40-second checks counted zero ordinary C++ allocations across all threads in 176 and 34 stable intervals. The longest consecutive runs were 131 and 26. Process changes and their two-second settling periods excluded 124 and 26 intervals respectively.

After the timestamp corrections, repeat the same paired 40-second check on 0.16.65. All 401 and 81 scans used snapshots. All 147 fast and 28 normal stable intervals completed without an ordinary C++ allocation. The longest consecutive runs were 98 and 19. The other 153 and 32 post-warm-up intervals included process changes or settling time. They recorded 10,010 and 2,555 allocations and are excluded from the stable-load claim.

### Five minutes with independent WDDM polling

Windows 11 Pro x64 build 26200, RTX 3080 Ti, Clang headless Release 0.16.63. The [100 ms](windows-mixed-100ms-0.16.63.csv.gz) and [500 ms](windows-mixed-500ms-0.16.63.csv.gz) logs repeat the [whole-process comparison](#whole-process-cpu-time-and-controlled-jobs). Run `python tools/windowsHistoryReport.py <log> <period>` to inspect each one. The controller bracketed all 3,000 alternating bursts after ten seconds of warm-up in each trial. Process history retained 300,000 ms in both. The second reader rechecked all 2,996 and 598 surviving process frames after exit, with no changed rankings or lost client observations inside the overlap.

The [previous recorder](#job-ranking-after-the-cpu-tie-fix) had process delivery p50 / p95 / p99 of 9 / 18 / 20 ms at 100 ms and 12 / 20 / 22 ms at 500 ms. Moving WDDM off the recording thread kept those delays similar under normal load. Only the controlled stall establishes behavior during a blocked call. All five hardware streams met 3,000 of 3,000 deadlines. Every process stream met its 3,000 or 600 deadlines except dedicated memory, which always arrived one process scan late for the lifetime check. No scheduled observations were missed at the source periods below. Partial counts overlap successful deliveries. Triples are p50 / p95 / p99 in milliseconds. Delivery starts at the due time. Pulse latency starts at the end of the worker operation.

| Stream | Partial at 100 / 500 ms | Delivery at 100 ms | Delivery at 500 ms | Pulse latency at 100 ms | Pulse latency at 500 ms |
| --- | ---: | --- | --- | --- | --- |
| CPU, RAM, disk, interface and VRAM hardware totals | 0 / 0 | 9 / 18 / 20 | 7 / 15 / 19 | — | — |
| Process CPU time and cycles, each | 23 / 10 | 9 / 18 / 20 | 11 / 19 / 21 | 67.7 / 76.9 / 79.2 | 272.8 / 469.1 / 476.0 |
| Working set | 94 / 40 | 9 / 18 / 20 | 11 / 19 / 21 | 167.6 / 176.6 / 179.4 | 572.8 / 581.3 / 582.8 |
| All-disk charges | 94 / 40 | 9 / 18 / 20 | 11 / 19 / 21 | 67.7 / 76.9 / 79.2 | 272.8 / 469.1 / 476.0 |
| All-interface charges | 3,000 / 600 | 9 / 18 / 20 | 11 / 19 / 21 | 99.3 / 108.6 / 110.9 | 304.5 / 500.8 / 507.7 |
| Dedicated memory | 0 / 0 | 109 / 118 / 120 | 511 / 519 / 521 | 187.2 / 197.5 / 202.2 | 596.3 / 605.1 / 606.5 |
| One-second engines | 300 / 300 | 109 / 117 / 119 | 511 / 519 / 522 | — | — |

The controlled jobs and workers ranked correctly in all 3,000 and 600 cycle, working-set, disk and TCP comparisons. Both directions for both workers matched the disk and TCP byte logs exactly. These are all-device charges. A median 99 processes denied network access in both runs. The expected client had more dedicated memory on every comparison. The first two 100 ms differences exceeded the 64 MiB texture by 80 and 44 KiB, respectively. All other differences were exact. The independently timed device busy windows had a median duration of 200 ms. The report found 1,497 and 1,498 distinct windows ending inside the trial, covering 299,146 and 299,417 ms. Neither these windows nor one-second engine observations establish GPU activity at 10 Hz.

Both held handles matched the recorder’s CPU time and cycles on every process interval. At 100 ms, CPU time alone selected 2,960 unique expected job and worker pairs, with 33 job ties and seven worker ties. At 500 ms, it selected 539, with 45 job ties and 16 leads for the other job. No job tie became a false lead. At 285,500 ms the pulse logs favored A by 15.625 ms while whole-process times favored B by 15.625 ms. Worker time outside a pulse contributes to the latter. The cycle comparison includes the entire process interval.

### Five minutes with post-exit network observations

Windows 11 Pro x64 build 26200, Clang headless Release 0.16.68, 2026-12-16. The [100 ms](windows-mixed-100ms-0.16.68.csv.gz) and [500 ms](windows-mixed-500ms-0.16.68.csv.gz) logs repeat the [mixed control](#five-minutes-with-independent-wddm-polling). Both bracketed all 3,000 alternating bursts by publication time, retained 300,000 ms of process history and met all 3,000 hardware deadlines per stream. After exit, a second reader rechecked 2,997 and 598 surviving process frames. No client observations were lost within the overlap.

| Network and process results | 100 ms | 500 ms |
| --- | ---: | ---: |
| On-time process intervals with correct controlled cycles, working set, disk and TCP | 3,000/3,000 | 600/600 |
| Network observations after exit across all processes | 976 in 295 intervals | 289 in 72 intervals |
| Denied processes per interval, min–max | 98–102 | 101–104 |
| Other missing network readings, total | 989 | 283 |
| Network publication after deadline p50 / p95 / p99, ms | 9 / 17 / 20 | 12 / 20 / 21 |
| End of transfer to publication p50 / p95 / p99, ms | 99.3 / 107.9 / 111.5 | 304.5 / 501.0 / 508.8 |

All network intervals were contiguous and partial. None overflowed. Both controlled workers' per-direction TCP and disk charges were exact, including the groups of five pulses per 500 ms observation. The socket workers stayed alive until the end of each recording. The [exit fixture](#network-rankings-after-worker-exit) checks independent post-exit totals. Whole-process time and cycles matched both held handles on every interval. CPU time gave a unique expected job and worker in 2,975 and 553 comparisons. There were 16 job and nine worker ties at 100 ms. At 500 ms there were 35 job ties and 12 leads for the other job. No job tie became a false lead. CPU time and cycles each had 76 and 31 partial intervals. Working sets and disk each had 373 and 106.

All dedicated memory observations found the expected worker one process interval late. The 64 MiB difference was exact except twice at 100 ms, by 80 and 44 KiB. Device busy covered 299,962 and 299,978 ms with median 200 ms windows. No end was ahead of the reader in these two recordings. All 3,000 intervals on the [100 ms grid](#gpu-coverage-across-3000-scheduled-intervals) at each cadence had incomplete engine lists and required wider busy and engine windows.

Two [allocation probes](#native-allocation-checks) counted zero ordinary C++ allocations in 194 and 38 stable sampling and publication intervals. The other intervals allocated 4,792 and 1,244 times respectively, including discovery and churn.

### GPU coverage across 3,000 scheduled intervals

The [0.16.65 report](../../tools/windowsHistoryReport.py) checks each 100 ms interval from 10,000 through 310,000 ms in the [0.16.63 recordings](#five-minutes-with-independent-wddm-polling). These are the latest windows visible in each publication. Identical windows count once. Clip at both boundaries, including a final observation returned during the drain. Reject overlapping source windows. Sum durations only. Never split the activity value into 100 ms estimates.

A full interval is **timely** if all windows needed to cover it reached the reader before the next 100 ms deadline, otherwise **late**. **Partial** means 1–99 ms of time coverage, and **empty** means none. Those four columns partition the 3,000 intervals. **Wide** counts intervals touching a source window longer than 100 ms. **Omissions** counts intervals touching an incomplete process list. Both overlap the first four columns. Delivery p50 / p95 / p99 measures milliseconds from a fully covered interval’s end until the reader had all its evidence.

| Stream | Process period | Timely | Late | Partial | Empty | Wide | Omissions | Delivery ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Device busy | 100 ms | 147 | 2,835 | 12 | 6 | 2,994 | — | 117 / 215 / 219 |
| Device busy | 500 ms | 92 | 2,894 | 11 | 3 | 2,997 | — | 115 / 214 / 218 |
| Process engines | 100 ms | 0 | 3,000 | 0 | 0 | 3,000 | 3,000 | 520 / 1,009 / 1,016 |
| Process engines | 500 ms | 0 | 3,000 | 0 | 0 | 3,000 | 3,000 | 923 / 1,411 / 1,418 |

Each engine series contained 301 intersecting windows including the one crossing the left boundary. All 300,000 ms had time coverage, but every interval had unresolved clients. Device busy covered 299,146 ms at 100 ms and 299,594 ms at 500 ms. The latter includes 177 ms from the last window crossing the right boundary that the earlier end-time count excluded. Two converted device timestamps in the 500 ms run ended 1 ms ahead of the recorder clock at publication, at 76,302 and 78,902 ms. The report flags the skew without shifting the intervals. Every nonempty interval in both streams depended on a wider reading. Neither source resolves adjacent 100 ms bursts.

Run `python -B tests/WindowsHistoryReportTest.py` for repeated, clipped, delayed, overlapping, unavailable and incomplete windows and the five-minute grid. The four tests passed on Windows. A separate per-millisecond count matched the coverage and timing categories across both streams in all 13 archived mixed recordings.

### Measuring buffered GPU delivery

The [native history probe](../../tools/windowsHistoryProbe.cpp) previously logged just the last busy interval from each publication. It waited one process period after the last burst. In six of the eight 100 ms logs through 0.16.68 the final busy timestamp fell 22–93 ms short of the end. Those logs cannot distinguish a missing observation from one delivered after the reader stopped.

Version 0.16.70 records every newly visible busy interval, including batches. Each `busy_batch` field contains an array of triples giving capture start and end in milliseconds and driver busy percent. All members of the batch share the time the reader received it. The [report](../../tools/windowsHistoryReport.py) rejects overlaps, invalid percentages and disagreement between a batch and its last observation. Older recordings retain their original interpretation. The controller reads publications for 1,500 ms after the final pulse to allow a 1,200 ms interval, another poll and clock deferral. No additional pulses are sent. Score only the original 3,000 scheduled 100 ms intervals after warm-up.

Clang headless Release, Windows 11 Pro x64 build 26200. In a six-second pilot the one-period drain ended at 16,100 ms with a final device window ending at 15,936 ms. The longer drain in a second pilot captured 31 intersecting busy windows and all 6,000 ms. The six [report tests](../../tests/WindowsHistoryReportTest.py) include a batch containing 0% and 100% readings, missing and invalid entries and an empty follow-up poll. The updated report preserved the GPU coverage counts across all 15 prior five-minute logs.

### Full batch coverage and a late GPU worker

On Windows 11 Pro x64 build 26200, Clang headless Release 0.16.70 captured [100 ms](windows-mixed-100ms-0.16.70.csv.gz) and [500 ms](windows-mixed-500ms-0.16.70.csv.gz) process history with 100 ms hardware deadlines. Both retained 300,000 ms. Both supplied all 3,000 hardware readings per stream, all 3,000 or 600 process readings per stream, and 300 engine deadlines. VRAM always arrived one process period late for lifetime verification. A fresh reader checked 2,996 and 598 surviving process frames after exit.

| Stream | Process period | Timely | Late | Partial | Empty | Covered ms | Delivery p50 / p95 / p99, ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Device busy | 100 ms | 115 | 2,873 | 12 | 0 | 299,984 | 116 / 214 / 219 |
| Device busy | 500 ms | 115 | 2,877 | 8 | 0 | 299,990 | 116 / 215 / 220 |
| Engines | 100 ms | 0 | 3,000 | 0 | 0 | 300,000 | 520 / 1,006 / 1,013 |
| Engines | 500 ms | 0 | 3,000 | 0 | 0 | 300,000 | 925 / 1,412 / 1,420 |

Each trial had 1,501 busy and 301 engine windows intersecting the [100 ms grid](#gpu-coverage-across-3000-scheduled-intervals). The first publication delivered 19 busy windows including warm-up. Subsequent batches contained at most one. A separate per-millisecond count matched both busy results. No interval ended ahead of the reader. Every grid interval required wider windows. All engine lists were incomplete.

At 500 ms all 3,000 pulses fit between their assigned publications. Cycles, working set, disk, TCP and VRAM identified the expected worker in all 600 comparisons. CPU time resolved 521, with 57 tied jobs and 22 leads for the other job. At 100 ms the GPU worker command assigned to 135,100 ms took 844 ms from submission through completion. The controller waited, then sent work for queued publications back to back. Fourteen bursts through 136,400 ms failed the timestamp check. The unfiltered comparisons against the planned schedule gave 2,986 exact disk and 2,987 exact network intervals. The 135,900 ms scan contained three 256 KiB disk and three 128 KiB network operations after seven scans with none from either controlled worker. The timestamp log shows their delayed execution. Retain the failed control separately from the [clean earlier recording](#five-minutes-with-post-exit-network-observations).

### Late and skipped workload commands

Version 0.16.71 changes the fixture and its report. The recorder is unchanged. Before starting a pulse the [controller](../../tools/windowsHistory.py) checks the remaining time until the next hardware deadline. If the 32 ms CPU operation cannot fit it records a skipped command and starts no work. The next command retains its scheduled job and direction. The [report](../../tools/windowsHistoryReport.py) counts every scheduled source interval as before. For workload comparisons and pulse latency, require the CPU, TCP and GPU timestamps to lie between consecutive publications, with no earlier command still outstanding at the first publication. A 500 ms comparison requires five qualifying pulses. Exclusions remain visible in the scheduled denominator.

Rechecking the [stalled recording](#full-batch-coverage-and-a-late-gpu-worker) left 2,985/3,000 controlled comparisons. Fourteen were mistimed and a fifteenth overlapped a late command from the preceding window. All 2,985 qualifying intervals matched the held handles for CPU time and cycles. Cycles, working set, disk, TCP and VRAM identified the expected worker throughout. CPU time resolved 2,946. This leaves 15 unverified intervals in that trial. None of the other 16 archived trials required exclusions.

A six-second Windows Clang headless Release control on build 26200 injected a 200 ms delay into the controller's first clock check. The log retained all 60 deadlines with one skipped event and 59 distinct pulses, starting with the second job. Both disk and network selected the expected job and worker on all 59. TCP charges were exact. One disk interval differed by 4,096 B. The [nine report tests](../../tests/WindowsHistoryReportTest.py) include the original failed recording, a skipped trigger and a subsequent burst sharing an interval with late work.

### Repeating the fast control after the worker stall

Windows 11 Pro x64 build 26200, Clang headless Release 0.16.71. The [full 100 ms repeat](windows-mixed-100ms-0.16.71.csv.gz) recorded all 3,000 scheduled bursts between consecutive publications with zero skipped or excluded commands. A separate six-second 500 ms pilot recorded all 60 bursts in 12 process intervals. The preceding [full 500 ms recording](#full-batch-coverage-and-a-late-gpu-worker) also passed the new timing checks. Both the failed and successful fast controls remain available for comparison.

All five hardware streams and the CPU, cycle, working-set, disk and network process streams delivered 3,000/3,000 on time. Publication delay after the deadline was 12 / 20 / 22 ms at p50 / p95 / p99. CPU time and cycles each had 23 partial intervals, working set and disk each had 90, and network had 3,000 with a median 103 denied processes and 153 total post-exit observations. Dedicated memory arrived one scan late for all 3,000 observations, at 112 / 120 / 122 ms. The two controlled jobs had the expected worker on every cycle, working-set, disk, TCP and VRAM comparison. Disk and TCP directions and bytes were exact. The VRAM difference was 64 MiB in 2,998 intervals and exceeded it by 80 and 44 KiB in two. All 3,000 pairs of whole-process times and cycles matched independently held handles. CPU time alone selected 2,953 unique expected job and worker pairs, with 16 job and 31 worker ties.

Both GPU series still required wider observations across all 3,000 intervals. Device busy covered 299,973 ms in 1,502 windows, with 99 timely, 2,890 late, 11 partially covered and zero empty intervals. The final window ended at 310,149 ms and reached the reader at 310,205 ms, adding 52 ms inside the test period compared with stopping after one process scan. No reading ended ahead of the reader. Each engine interval was late on the 100 ms grid and each list incomplete. Process history retained 300,000 ms and a second reader rechecked 2,995 surviving frames after worker exit.

### Reopening with independent WDDM polling

The [desktop trial](#following-an-exited-worker-through-tray-reopen) used 32 ms pulses in two separate 310-second Clang Release runs on 0.16.63. Each used a private desktop, real Vulkan and a simulated tray callback. The [worker logs and selection checks](windows-reopen-0.16.63.csv.gz) cover one pulse per visible process scan. Every burst with a following trigger finished before it. The workers exited while the timeline was hidden. Both recordings retained 300,000 ms of CPU coverage. At 100 and 500 ms, respectively, the renderer submitted 2,815 and 2,793 frames before hiding, then 79 each after reopening.

| Process period | Pulses | Restored pin | Adjacent checks | Passed |
| --- | ---: | ---: | --- | ---: |
| 100 ms | 261 | 21,745 ms | 21,652 and 21,852 ms | 18/18 |
| 500 ms | 53 | 21,749 ms | 21,254 and 22,255 ms | 18/18 |

Each time checked the CPU-time, cycle, working-set, disk, TCP and dedicated-memory results against the logged worker IDs. Both pins identified a CPU worker with 31.25 ms of charged time. The working-set and dedicated-memory checks used the preceding pulse, matching their observation times. All six VRAM comparisons had an exact 64 MiB lead. These checks cover restored selection and query results. A live Explorer interaction and pixel inspection are outside this fixture.

### Retained selections after worker exit

Windows 11 Pro x64 build 26200, 2026-12-16, 0.16.76. The [desktop controller](../../tools/windowsHistory.py) now records CPU and GPU cleanup on the idle job as well as the active worker's timestamps. It rejects a trial if either job finishes after the next publication. The [inspection probe](../../tools/windowsInspect.hpp) still checks the restored pin and its two neighbors. It also checks each retained pair of consecutive publications with a preceding memory action. The first command has no earlier action for the gauge comparison and the last has no subsequent publication before exit. The log accounts for both separately.

For a pair to match, the process and network histories must each have one complete interval between their respective trigger times. Use the midpoint of their intersection for hover and point queries. The range queries cover each stream's own window. Each disk and TCP worker must match both direction and bytes. Check the RAM worker against the preceding trigger. VRAM requires both GPU clients on the adapter, the correct snapshot for the preceding action and a larger reading for the active worker. Record the measured difference separately. Report CPU time independently of cycle counts. The worker check uses cycles where supported. The three original pin checks also require unique CPU-time winners and an exact 64 MiB lead.

The [worker timestamps and results](windows-reopen-0.16.76.csv.gz) come from two separate 310-second Clang Release runs with 32 ms pulses. Follow the [private desktop procedure](#following-an-exited-worker-through-tray-reopen) without `--quick`. Each ran Vulkan, hid the timeline, let both jobs exit and reopened it through a simulated shell callback. In the CSV each inspected row uses the command in that row for interval charges and the previous command for RAM and VRAM. A pin column belongs to the command that produced the corresponding value.

| Process period | Commands | Expired | Unpaired | Identified | Unique CPU time | Exact 64 MiB lead | Pin and neighbors, ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 100 ms | 261 | 13 | 2 | 246/246 | 245 | 246 | 21,753 and 21,652 / 21,852 |
| 500 ms | 53 | 2 | 2 | 49/49 | 47 | 49 | 21,758 and 21,255 / 22,255 |

Both recordings retained 300,000 ms of CPU coverage. The shortest time from the end of either job's work to the next trigger was 61.38 ms at 100 ms and 373.27 ms at 500 ms. All 36 pin checks passed. The wider comparison found one CPU-time job tie in fast capture and two worker ties in normal capture. Cycles resolved all three. Every inspected row matched RAM, disk, TCP and VRAM. These are comparisons of known jobs after exit. The separate [3,000-interval trial](#repeating-the-fast-control-after-the-worker-stall) measured continuous load. The desktop trials issued work only before the window was hidden.

Short `--quick` controls ran at both cadences with Clang Debug, Release and MSVC package. All 282 comparable intervals identified the expected worker. Four had CPU-time ties. In each trial the first two VRAM differences exceeded 64 MiB by 80 and 44 KiB, respectively. All other differences were exact. The tests exercise the desktop's queries and restored selection on a private desktop. Explorer and final screen pixels remain outside this check.

### Bursts while the timeline is hidden

Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, Windows Clang Release 0.16.79. Use the same two independent jobs and [private desktop](#retained-selections-after-worker-exit) as the previous trial. Build the `procglass_windows_scrub_probe` and `procglass_windows_history_probe` targets. From the repository root run the following separately at 100 and 500 ms. Add `--quick` for eight seconds of commands in a 15-second session.

```powershell
$bin = "build/windows-clang-release"
foreach ($period in 100,500) {
    python tools/windowsHistory.py "$bin/procglass_windows_history_probe.exe" $period "$period.csv" --desktop "$bin/procglass_windows_scrub_probe.exe" --tray-bursts > "$period.log"
}
```

After ten seconds of warm-up, each process deadline starts a command for one job and cleanup for its peer. The controller alternates jobs and switches disk and TCP direction every two commands. The probe pins a visible point at about 24 seconds, hides the window at 27 seconds and continues issuing commands with the Vulkan renderer closed. It reads only the two latest endpoints and their scheduled deadline under the recorder lock. The pipe write and all worker calls occur after it releases the lock. The tray uses its normal path without copying a five-minute history on each wake.

The final observation at 310 seconds bounds the last command. Both jobs exit before the simulated shell reopens the timeline at 312 seconds. A skipped deadline or a worker crossing the next observation fails the trial. The controller checks both jobs’ QPC times against the next process and network observations with a millisecond allowed for truncation. Trigger latency runs from the scheduled process deadline to the controller notification in the desktop. It excludes time spent waiting for the worker. As in the previous trial, the first command lacks a preceding memory action. Each remaining pair that still fits in the five-minute publication must match at hover, point and range. The run ends at 320 seconds.

| Process period | Visible / hidden commands | Expired / unpaired | Identified after reopening | CPU time alone | Hidden trigger p50 / p95 / p99, ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 172 / 2,828 | 24 / 1 | 2,975/2,975 | 2,940 | 5 / 8 / 9 |
| 500 ms | 35 / 565 | 4 / 1 | 595/595 | 587 | 8 / 9 / 9 |

The [two command logs and inspection reports](windows-tray-bursts-0.16.79.zip) contain every deadline, both workers’ timestamps and all retained checks. Run `python tests/WindowsHistoryReportTest.py` to check the schedules, pin IDs, comparison windows and results. All 3,600 commands fit their intervals, including all 3,393 issued while hidden. Both recordings kept 300,000 ms of CPU coverage. At 500 ms this desktop trial issued one command per process deadline. The [separate 3,000-burst trial](#full-batch-coverage-and-a-late-gpu-worker) checks five commands per 500 ms interval.

Cycles, RAM, disk and TCP direction and bytes, and VRAM identified the expected worker throughout the comparable intervals. Each VRAM lead was 64 MiB. CPU time failed to identify the expected job and worker 35 times at 100 ms, including 21 tied jobs, 11 tied workers with one overlap and one lead for the idle job. At 500 ms three job ties and five worker ties accounted for all eight misses. All 36 checks at the restored pins and neighboring points passed. The driver, shell simulation and single-adapter limits of the preceding desktop test still apply.

Short continuous runs on Windows Clang Debug and Release at 100 ms and MSVC package at both periods identified all 252 comparable intervals. The original 500 ms Clang Release fixture identified all 15 comparable intervals. In both archived trials, separately substituting a worker PID at a pin and omitting one retained interval caused the replay check to fail.

### Sleep and automatic resume

Windows 11 Pro x64 build 26200, 2026-12-16, Clang headless Release 0.16.81, one S3 transition. Build `procglass_windows_sleep_probe` with the [headless preset](../BUILDING.md#headless-builds-and-checks). The [standalone observer](../../tools/windowsSleepProbe.cpp) starts ordinary 100 and 500 ms process recorders with 100 ms hardware deadlines. Run it with `--baseline` for the awake control or `--observe` to hold both readers. After `ready`, put the system to sleep separately for at least five seconds and wake it. The observer never initiates sleep or changes a system setting.

This test used a temporary copy of the active plan with hybrid sleep off, an absolute [wake timer](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-setwaitabletimer) due in 40 seconds and a separate [sleep request](https://learn.microsoft.com/en-us/windows/win32/api/powrprof/nf-powrprof-setsuspendstate). The Power Troubleshooter event recorded 10:17:30.933 to 10:18:41.337 UTC, target and effective state 4, zero hibernation reads and writes and the timer owner. The request took about 70 seconds to return. The timer deadline alone does not measure time asleep. The original plan was restored, the temporary copy removed and no wake timer remained.

The poll spanning sleep advanced 64,556 ms on the boot clock and 107 ms on the awake clock. Excluding one second at each uncertain edge left 62,556 ms for inspection. Each bit in the masks below indicates at least one observation in the window. From bit 0 through 11 these are CPU, RAM, disk read and write, interface receive and transmit, GPU busy, VRAM, process scan, process network, engine clients and dedicated memory clients. GPU checks use adapter slot zero. The recovery window starts two seconds after the poll and ends at the next publication read about eight seconds later.

```text
period_ms=100 baseline=fff pin_ms=11956
period_ms=500 baseline=fff pin_ms=11756
ready
elapsed_ms=64556 awake_ms=107 suspended_ms=64449
period_ms=100 gap_ms=[19180,81736) during=000 cpu_covered_ms=0 resumed=fff retained=1
period_ms=500 gap_ms=[19172,81728) during=000 cpu_covered_ms=0 resumed=fff retained=1
```

The held and reopened process frames matched in identity, endpoints and sample count. Both hardware histories still covered the original points. This verifies recorder publication and gap handling on this machine. It does not measure first-sample latency after wake or test the shell or driver replacement.

### Cost with independent WDDM polling

Windows Clang Release 0.16.63, build 26200. Repeat the [R-005 workload](#windows-monitoring-costs-at-both-process-cadences) in forward order. The [raw observations](windows-costs-0.16.63.csv) include frame submissions and two new background request rates. A GPU request can read both dedicated memory and engines. A path request can read up to 128 executable paths. Timer wakes count recorder timer expirations. The request counts describe work handed to each thread. Total scheduler wakeups remain unmeasured.

The baseline eight-way build took 12.111 seconds with ProcGlass absent. Triples show idle / build / mixed. GPU percentages use ProcGlass’s busiest WDDM engine. A dash means no engine observation. Each visible window submitted about 120 frames/s. No other probes ran during this pass.

| Mode | Process ms | CPU ms/s | Private MiB | Timer wakes/s | Path batches/s | GPU % | Build seconds |
| --- | ---: | --- | --- | --- | --- | --- | ---: |
| Sampler | 500 | 13.7 / 31.6 / 21.5 | 41.1 / 41.7 / 41.7 | 10.0 / 9.9 / 10.1 | 0.0 / 1.2 / 0.5 | — | 12.368 |
| Sampler | 100 | 56.6 / 69.5 / 64.5 | 73.8 / 74.3 / 74.3 | 10.0 / 10.0 / 10.0 | 0.0 / 5.3 / 0.4 | — | 12.824 |
| Tray before open | 500 | 31.2 / 39.4 / 48.8 | 44.0 / 44.5 / 44.5 | 12.5 / 11.6 / 13.7 | 0.4 / 1.2 / 0.1 | — | 12.285 |
| Tray before open | 100 | 30.9 / 40.7 / 30.9 | 76.8 / 77.3 / 77.3 | 13.0 / 11.3 / 14.7 | 0.0 / 2.1 / 0.0 | — | 12.277 |
| Tray after hide | 500 | 25.1 / 26.9 / 19.3 | 93.9 / 93.8 / 94.1 | 13.7 / 11.5 / 14.4 | 0.0 / 1.1 / 0.1 | — | 12.180 |
| Tray after hide | 100 | 30.9 / 59.7 / 38.6 | 162.4 / 162.3 / 162.3 | 12.8 / 10.9 / 11.1 | 0.0 / 2.0 / 2.7 | — | 12.214 |
| Visible | 500 | 123.0 / 228.9 / 52.1 | 205.1 / 205.5 / 205.8 | 11.9 / 11.5 / 14.6 | 0.0 / 0.9 / 0.0 | 5.9 / 5.6 / 6.5 | 12.804 |
| Visible | 100 | 138.7 / 227.7 / 61.7 | 269.7 / 270.1 / 270.3 | 12.5 / 11.5 / 12.2 | 0.0 / 1.9 / 0.0 | 6.6 / 6.6 / 3.9 | 12.897 |
| Scrubbing | 500 | 100.3 / 202.9 / 69.5 | 204.8 / 205.5 / 205.5 | 12.1 / 11.3 / 13.3 | 0.0 / 1.2 / 0.0 | 5.8 / 5.8 / 8.1 | 13.074 |
| Scrubbing | 100 | 113.8 / 220.5 / 79.1 | 271.8 / 271.9 / 272.4 | 12.1 / 11.3 / 11.7 | 0.0 / 2.0 / 0.5 | 5.8 / 5.7 / 7.4 | 12.817 |

In every measured window there was one GPU request per process scan. The 500 ms setting dispatched 286 GPU requests (1.97–2.03/s) and 80 path batches. At 100 ms these counts rose to 1,439 GPU requests (9.98–10.01/s) and 197 path batches. No GPU request was still running at the next scan. The sampler with a published copy occupied 52.84 and 118.23 MiB at 500 and 100 ms, compared with [52.61 and 118.31 MiB on 0.16.59](#cost-with-process-cycle-history).

Idle tray CPU before opening the window was similar at both cadences this time. Other passes and modes vary enough that this comparison cannot isolate the CPU cost of the new thread. The faster cadence consistently uses more memory and now dispatches about eight more GPU requests per second with default graphs. Keep 500 ms as the resident default. The 100 ms setting separates adjacent bursts.

## Device attribution

R-082 source check on Windows 11 x64, 2026-12-15. The local `typeperf -q` inventory included Process V2 I/O byte rates, physical disk rates and network interface counters. None of those counters identifies both a process lifetime and a physical disk or interface. The live monitor leaves the contributor lists unavailable.

| Source | Scope and join limits |
| --- | --- |
| [Process I/O](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-io_counters) | Read and write totals on a process handle lack a disk number, socket or interface. Cache hits, deferred writes and other device operations break any equality with physical transfers. |
| [Disk completion events](https://learn.microsoft.com/en-us/windows/win32/etw/diskio-typegroup1) | A timestamped read or write carries transfer bytes, disk number and, on supported schemas, an issuing thread ID. Qualify the thread lifetime at issue, its owning process lifetime and the disk binding. A completion thread or a PID looked up after the fact cannot establish these. Writeback can belong to a system worker. |
| [TCP](https://learn.microsoft.com/en-us/windows/win32/etw/tcpip-typegroup1) and [UDP](https://learn.microsoft.com/en-us/windows/win32/etw/udpip-typegroup1) events | The examined schemas carry a PID, size and addresses without the interface LUID or GUID. A current route or local address cannot prove which interface handled a past event. Protocol headers, retransmission, tunneling and offload also prevent treating transport bytes as interface octets. |
| [TCP extended statistics](https://learn.microsoft.com/en-us/windows/win32/api/iphlpapi/nf-iphlpapi-getpertcpconnectionestats) | Connection data counters require prior enablement and miss UDP. They do not prove which interface carried each transfer. |
| [Interface counters](https://learn.microsoft.com/en-us/windows/win32/api/netioapi/ns-netioapi-mib_if_row2) | The interface identity and octets by direction establish device totals without identifying processes. |

Before enabling a live source, qualify the [optional trace](../architecture/0005-windows-optional-tracing.md) with a permitted account. A loss, a clock discontinuity or a changed device binding must interrupt attribution. The [session controller requirements](https://learn.microsoft.com/en-us/windows/win32/api/evntrace/nf-evntrace-starttracew) prevent treating tracing as an ordinary desktop dependency. The test account had a medium-integrity token, a deny-only Administrators SID and no enabled Performance Log Users membership. No trace was armed. Synthetic Windows observations exercise jobs, directions, selection overlap, lost coverage, PID reuse and device changes. The subsequent [two-disk qualification](#live-physical-disk-qualification) tested native disk joins in the standalone probe. Production contributor lists and network attribution remain open.

Two simultaneous transfer checks used a 64 MiB TCP stream from one loopback socket to another and a single uncached reader of a new 2 MiB file on disk 1. In 3.22 and 3.23 seconds the raw physical disk read counter advanced by 1,052,358,656 and 1,086,381,056 bytes. Both other disks reported zero read bytes. Across the surrounding counter windows the only active physical interface received 459,796 and 5,570 bytes and sent 14,701 and 2,097 bytes, including unrelated traffic. Loopback is deliberately absent from the hardware charts. These runs show why socket bytes cannot be assigned to the active adapter. They do not verify physical network transfers or per-job attribution on separate devices.

### Windows process disk charges

**Windows charged the original writer before it exited.** On Windows 11 Pro x64 build 26200, the process snapshot contained a 368-byte region between the thread array and the image name. The first 40 bytes matched the five cumulative counters in the [System Informer native header](https://github.com/winsiderss/systeminformer/blob/master/phnt/include/ntexapi.h). The probe accepts only that build and layout. Unknown layouts leave CPU and working sets usable. A process lifetime change or any decrease in the five counters invalidates the delta.

On 2026-12-16, `windows-clang-headless-release` 0.16.27 ran `procglass_windows_disk_charges.exe --compare C E` and repeated with the drives reversed. Each volume was a different fixed, single-extent NTFS disk with at least 1 GiB free. Each test created a unique directory, wrote 64 blocks of 64 KiB to a new delete-on-close file, read and verified every block, flushed, verified the extents and removed the directory. All 20 trials completed without elevation or tracing. [Per-trial counters](windows-disk-charges-0.16.27.csv) include process charges across disks and separately sampled physical PDH deltas on the target disk. A blank writer field means that the holder did the writing itself.

| Mode, four trials each | Read charged to holder | Write charged to holder | Write charged to separate writer | Physical disk writes |
| --- | ---: | ---: | ---: | ---: |
| Direct | 4,096–4,100 KiB | 4,100–4,148 KiB | — | 4,408–4,544 KiB |
| Cached, immediate flush | 0 | 4,100–4,128 KiB | — | 4,108–4,168 KiB |
| Cached, wait before flush | 0 | 4,100–4,172 KiB | — | 4,116–39,957 KiB |
| Writer exited, immediate flush | 0 | 0–4 KiB | 4,096–4,128 KiB | 4,104–4,168 KiB |
| Writer exited, wait before flush | 0 | 0–48 KiB | 4,096–4,128 KiB | 4,120–10,408.5 KiB |

Direct reads charged 64–65 operations. Cached readback charged zero in all 16 cases. In all eight separate-writer trials the worker measured 64–72 writes before exit and zero flushes. The holder waited for exit before readback and recorded one flush. The earlier [physical issue measurements](#asynchronous-writeback) put the controlled transfers after exit in those modes. These are separate runs. Windows can charge a process for a cached write well before a different thread issues the physical request. Neither the file layout nor the charge identifies the cause of extra operations. Leave the difference unassigned. PDH includes concurrent traffic, and a process can also incur charges outside the fixture file or disk.

The self-read before exit measures counter semantics. A recorder polling every 100 ms can miss that entire lifetime. Sustained alternating-worker checks and live retention are separate requirements.

Version 0.16.28 reads these counters at both process cadences without an additional system query. Two buffers of 2,048 cumulative records and one buffer of 2,048 deltas cost 288 KiB on x64. History reuses the process sample's two rate fields. A lifetime that appears or disappears, an unknown layout or a reset leaves that process uncovered. A whole scan without usable deltas has no charge measurement. Valid zero deltas indicate observed inactivity. The timeline ranks jobs by combined rate at a point and integrates only the covered time within a selection. The all-disk ranking never uses the selected device as a denominator.

### Alternating disk workers

On Windows 11 Pro x64 build 26200, `windows-clang-headless-release` 0.16.29 ran `procglass_windows_disk_charges.exe --bursts C E` and repeated with the drives reversed. Each child prepared one 4 MiB direct, write-through file and verified its contents and physical extents. The two workers shared one job. Each cycle scheduled four separate 100 ms intervals for A writing, B writing, A reading and B reading. The worker timed each operation with QueryPerformanceCounter. [Both runs](windows-disk-bursts-0.16.29.csv) use microseconds relative to the first scan call and milliseconds on the capture clock for frame bounds.

**All 80 bursts fell between the corresponding snapshot calls.** The expected job ranked first and the expected worker led it in 80/80 intervals, including a second query of an owned publication after both workers exited. Each worker had exactly 4 MiB charged in the expected direction and zero in the other. The target disks reported 160 MiB plus 32 KiB of reads during read intervals and 160 MiB plus 384 KiB of writes during write intervals. Extra device traffic remains unattributed. The process list reported partial coverage in 35/40 and 2/40 intervals respectively. Both controlled workers had valid readings. A partial interval does not establish a total for all jobs.

The 80 observed intervals lasted 89–111 ms. At p50 / p95 / p99, scan start lagged its nominal deadline by 6.91 / 14.64 / 16.23 ms. The snapshot and capture update took 2.76 / 3.80 / 4.35 ms. The charges became queryable 77.04 / 88.51 / 91.82 ms after the operation finished. These nearest-rank percentiles measure capture before desktop publication. The probe checks the production snapshot, attribution and hover paths, with an independent fixture scheduler. The five-minute resident run belongs to R-090. No trace was armed.

### Windows network query cost

On Windows 11 Pro x64 build 26200, the [native information class and structure](https://github.com/winsiderss/systeminformer/blob/master/phnt/include/ntpsapi.h) matched a 16-byte pair of received and sent counters. The reader dynamically resolves [NtQueryInformationProcess](https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntqueryinformationprocess), checks for at least build 26100 and tests class 114 on its own process. It rejects errors and other return sizes. Successful zero readings indicate measured inactivity only after a valid baseline. The build check alone cannot establish support.

On 2026-12-16, `windows-clang-headless-release` 0.16.30 ran `procglass_windows_network_probe.exe --measure 100` and `--measure 500` on an ordinary desktop. Each pair made 120 scans after warm-up, alternating query order on each shared process snapshot. Times exclude process discovery, capture and publication. CPU uses coarse thread times and is approximate.

| Period | Handle policy | Readings | Denials | Successful opens | Peak retained | Query p50 / p95 / p99 (µs) | CPU (ms/s) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 ms | Reopen | 16,942 | 12,120 | 16,942 | 0 | 942 / 1,020 / 1,200 | 9.11 |
| 100 ms | Reuse | 16,942 | 12,120 | 2 | 142 | 152 / 165 / 393 | 1.30 |
| 500 ms | Reopen | 16,973 | 12,005 | 16,973 | 0 | 975 / 1,094 / 1,196 | 1.82 |
| 500 ms | Reuse | 16,973 | 12,005 | 51 | 148 | 160 / 473 / 830 | 0.26 |

Denials include repeat observations of protected processes. Reuse skipped 11,918 and 10,905 previously denied opens respectively. The cache retries after five seconds, checks PID and creation time, drops departed processes and rejects signaled handles. It retains up to 256 handles, using one temporary handle at a time above that limit. Two sorted entry buffers plus the output buffer reserve 192 KiB for 2,048 lifetimes on x64. No rights beyond limited query and synchronization are requested. These checks cover query cost. The process counters have no adapter identity.

### Windows network loopback trials

On 2026-12-16, `windows-clang-headless-release` 0.16.32 ran the live Windows recorder at 100 ms on build 26200. Run `python tools/windowsNetwork.py build/windows-clang-headless-release/procglass_windows_network_probe.exe` to repeat the [80 intervals](windows-network-loopback-0.16.32.csv). The fixture creates two independent jobs with three socket workers each. The jobs alternate after each publication. On each job's turn its busiest worker alternates between sending 64 KiB to each of two peers and receiving 64 KiB from each. Each receiver validates its payload. The harness checks every endpoint's direction, the top job, its busiest worker and the job's integrated bytes in the owned publication.

| Loopback | Correct job, worker and direction | Combined process charges | Physical interface received | Physical interface sent |
| --- | ---: | ---: | ---: | ---: |
| TCP IPv4 | 20/20 | 5 MiB | 7,406 B | 10,874 B |
| TCP IPv6 | 20/20 | 5 MiB | 4,224 B | 2,177 B |
| UDP IPv4 | 20/20 | 5 MiB | 12,013 B | 5,846 B |
| UDP IPv6 | 20/20 | 5 MiB | 7,867 B | 7,277 B |

Every burst began after the previous publication and finished before the next process network query. The harness compares QueryPerformanceCounter timestamps across processes and reports microseconds relative to the first warmed publication in each run. The network windows use the recorder's own millisecond clock. They lasted 88–112 ms. From the last worker completion to publication, nearest-rank p50 / p95 / p99 took 99.61 / 108.12 / 111.53 ms. The fixture starts work immediately after a publication, so most of this delay is the wait for the next deadline.

Each 128 KiB loopback payload was charged to both endpoints, giving 256 KiB combined. Sockets stayed open throughout the measured intervals. The single physical interface recorded independent background traffic. None of its octets are assigned to a loopback worker. Each interval measured 152–156 process lifetimes with 98 denied and 0–6 other missing readings, so all 80 intervals are partial. Remote payload accounting, retransmissions and simultaneous traffic over two physical interfaces remain unverified. Only one physical adapter was available.

### Windows network counters after exit

On Windows 11 Pro x64 build 26200 the [loopback workers](../../tools/windowsNetwork.py) sent a 128 KiB burst over each of TCP and UDP, IPv4 and IPv6. An initial check of handles opened while the workers were alive returned 16-byte process network totals after exit in all four cases. Dedicated UDP peers retained the same totals. On TCP, each endpoint also had a small send charge after closing its socket. In one IPv6 trial another byte appeared between the 100 and 500 ms reads after exit. A process observation cannot be interpreted as exact application payload or a guarantee against later charges.

Version 0.16.66 keeps at most 256 post-exit readings in 8 KiB on x64, one for each already retained handle. No new handle is opened for an absent worker. Only a signaled handle that was previously measured can supply an exit observation. The [native fixture](../../tests/WindowsProcessTest.cpp) validates both a missing process and a still-present snapshot row against an independently held handle. The next read releases these observations. A still-running process omitted from a scan supplies no exit reading.

### Network rankings after worker exit

On 2026-12-16, version 0.16.68 on Windows 11 Pro x64 build 26200 ran the [two-job control](../../tools/windowsNetwork.py) with `--exits` before the path to `procglass_windows_network_probe.exe`. Clang headless Debug, Release and MSVC headless Release each ran both process periods, both directions, TCP and UDP over IPv4 and IPv6. In each pair of adjacent windows the first job sent 128 KiB from one worker to two peers. The second job reversed the direction. Each controller waited for its three workers to exit. The [timestamps and readings](windows-network-exits-0.16.68.csv) place each transfer and all three exits between a warmed publication and the start of the next network scan.

| Process period | Correct job, worker and direction | Observed window | Exit confirmation to publication p50 / p95 / p99 |
| --- | ---: | ---: | ---: |
| 100 ms | 24/24 | 91–110 ms | 87.56 / 98.13 / 99.03 ms |
| 500 ms | 24/24 | 490–508 ms | 485.39 / 491.41 / 493.99 ms |

The probe checked hover, point and range rankings, worker absence from the live rows and unchanged historical charges in a new publication after a further 550 ms. It matched each independently held handle by creation time and required it to be signaled. All 288 process receive and send deltas matched the first independent read. Each UDP job recorded 262,144 B including both endpoints. Each TCP job recorded 262,148 B, four extra send bytes across two closed connections. Two TCP send counters increased by another byte on the later read, once on IPv4 and once on IPv6. Neither changed the recorded interval.

Readings covered 160–175 processes including 5–11 exits per interval, with 98–100 denied and 0–5 missing. All intervals were partial. The single physical interface recorded 278,520 B received and 65,035 B sent independently across the trials. The open-socket Clang Release control still matched all 80 transfers exactly. These loopback trials leave remote traffic, retransmission and simultaneous use of two physical adapters untested.

### TCP retransmissions with a paused receiver

Windows 11 Pro x64 build 26200, 2026-12-16, version 0.16.72. Build `procglass_windows_network_probe` with a Windows headless test preset. Run `python -B tools/windowsTcp.py path/to/procglass_windows_network_probe.exe output.csv` with a new filename. The [fixture](../../tools/windowsTcp.py) uses fresh TCP connections between independent local jobs, IPv4 and IPv6 loopback, and process periods of 100 and 500 ms. Each sender queues 256 KiB once. The receiver checks the complete contents immediately or waits 2,000 ms of scheduled time before reading. The 4 KiB receive buffer lets the window close. No packet filter or system setting changes.

The [24 trials](windows-tcp-0.16.72.csv) include Clang headless Debug, Release and MSVC headless Release. Each starts with a warmed baseline. At every boundary the probe checks hover and point workers and integrates both directions over the growing range. It compares process history against a separate handle checked by creation time and each socket's [TCP_INFO_v0](https://learn.microsoft.com/en-us/windows/win32/api/mstcpip/ns-mstcpip-tcp_info_v0). QPC timestamps bracket the operations and the separate reads. The socket queries follow publication. A charge arriving between those reads can fail the comparison even if the eventual totals match. Each `interfaces` entry retains physical slot, received octets and sent octets for its own pair of reads. The probe rejects changes in slot identity.

| Process period | Receiver | Intervals checked | Process bytes per endpoint per transfer | Physical RX / TX across six trials |
| --- | --- | ---: | ---: | ---: |
| 100 ms | Immediate | 180/180 | 262,144 | 70,530 / 68,743 |
| 100 ms | Paused | 180/180 | 262,146 | 281,243 / 57,874 |
| 500 ms | Immediate | 36/36 | 262,144 | 332,899 / 59,317 |
| 500 ms | Paused | 36/36 | 262,146 | 37,283 / 32,521 |

The measured pauses were 1,987–2,009 ms from send completion to receive start. All 12 stalled transfers showed a closed send window and an increase in the sender's retransmitted byte count before the receiver resumed. By the end each sender reported two retransmitted bytes and no timeout episodes. Both endpoints counted those two bytes in their respective direction. At 100 ms the initial 12,288 B were followed by two separate one-byte intervals, then 249,856 B on resumption. At 500 ms the first byte was already included in the initial 12,289 B. The [five checks](../../tests/WindowsTcpTest.py) include shifting a byte between publications while preserving the total.

All intervals were partial, with 101–102 denied process queries. The single physical interface counted unrelated background traffic. None of those bytes were charged to the loopback workers by device. This establishes TCP zero-window behavior on this build. Packet loss over a remote link, two physical interfaces in simultaneous use and native older systems still need separate trials.

### Network history without process counters

Windows 11 Pro x64 build 26200, 2026-12-16, 0.16.73. The [earlier MSVC job](https://github.com/vordhosbnbg/procglass/actions/runs/49743213542/job/153236572683) ran on build 26100. It passed the network tests but did not exercise the build check below 26100. The [new CI job](../../.github/workflows/ci.yml) runs separately on [Windows Server 2022](https://learn.microsoft.com/en-us/windows/release-health/windows-server-release-info). The [recorder test](../BUILDING.md#headless-builds-and-checks) rejects unknown and newer builds in legacy mode. A native result is pending.

On build 26200, Clang headless Debug, Release and MSVC headless Release each measured one process in the native probe. All three rejected the legacy-only mode. With `--require-interface`, all 12 held and current publications contained measured process network intervals and finite receive and transmit rates. Each run checked both 500 and 100 ms process sampling before and after a hardware cadence change. A rate of zero is valid.

For a separate simulation, a temporary source copy replaced only the body of `systemBuild()` with `return 20348;`. Running the CI PowerShell step locally with MSVC headless Release left the test process unmeasured, with one missing reading, zero denied and zero opened or retained network handles. The next empty scan cleared the missing count. All four publications kept both interface directions and no process network intervals. This exercises the fallback on the installed kernel. Native pre-26100 Windows and older Windows 11 compatibility still need verification.

**Native follow-up, 2026-12-16.** The [Windows Server 2022 job on b2e7c82](https://github.com/vordhosbnbg/procglass/actions/runs/49771263318/job/153330345390) passed `windows.network-counters` and `procglass_windows_recorder_test.exe --require-legacy-network` in MSVC headless Release. The recorder requires a known build below 26100, unavailable process counters, empty process network intervals and finite receive and transmit interface readings at both cadences. This covers the older kernel fallback. A Windows 11 client before 24H2 remains untested.

### Overlapping Windows network jobs

Windows 11 Pro x64 build 26200, 2026-12-16, 0.16.75. The [12 recordings](windows-links-0.16.75.jsonl.gz) cover Windows Clang headless Debug, Release and MSVC headless Release, each with TCP and UDP over IPv4 and IPv6 loopback. Each controller started two independent jobs with one monitored worker each. After a baseline, 12 process intervals alternated the jobs, 12 ran both in opposite directions and six left the connections open without traffic. Job A transferred 32 KiB and B transferred 16 KiB per burst. Each operation also sent a four-byte TCP request and received a 24-byte acknowledgment. A UDP burst used numbered 1,024-byte datagrams. Both endpoints checked contents and logged signed byte counts. The worker's QPC times bracket the entire exchange. Only ordering within one peer uses its monotonic clock.

All 432 transfers matched their job, worker, direction and byte counts in published history. Across all 360 intervals, the probe checked point and hover rankings and the growing selection against lifetime-checked process handles. Each job's TCP counts also matched its own socket. The observed process windows spanned 80–116 ms with 101 denied processes throughout. Every worker finished at least 68 ms before the next network scan. Exchange duration at p50 / p95 / p99 was 5.78 / 6.16 / 6.31 ms, including the deliberate 5 ms pause between halves. The 144 pairs overlapped for at least 5.30 ms each.

Per trial, including control traffic, A received 295,344 and sent 294,984 bytes. B received 147,888 and sent 147,528. Across the 12 trials the single physical interface independently received 568,983 and sent 197,056 octets of unrelated traffic. Each sample records the physical slot, interface LUID and octet differences at the time of that read. Process history stays scoped to all interfaces. [Eight tests](../../tests/WindowsLinksTest.py) replay the log and inject errors including a missed interval, a duplicate datagram, wrong direction, shifted timing and exchanged physical totals with the same aggregate. The two-adapter examples in those tests are synthetic.

Build `procglass_windows_network_probe` with `windows-clang-headless-release`. Use a new output file for every capture. Replay works without sockets or a Windows host.

```powershell
$probe = "build/windows-clang-headless-release/procglass_windows_network_probe.exe"
python tools/windowsLinks.py measure tcp $probe build/links-tcp4.jsonl --loopback 4
python tools/windowsLinks.py verify docs/performance/windows-links-0.16.75.jsonl.gz
```

For the outstanding two-link trial, use two controlled LAN paths. Replace the documentation addresses below with the actual client and peer addresses and 3 and 7 with the client's interface indices from `Get-NetIPAddress`. Run each peer command on its corresponding peer in a separate terminal, then the measurement on Windows. The [fixture](../../tools/windowsLinks.py) accepts one connection from the specified client, serves the fixed sequence and exits. Start both peers anew for each protocol and address family. For UDP, use `udp` in all three commands and make the same ports available for TCP control and UDP data. Repeat with IPv6 addresses. The two machines need no clock synchronization.

```powershell
python tools/windowsLinks.py peer tcp 0 192.0.2.2 192.0.2.1 43100
python tools/windowsLinks.py peer tcp 1 198.51.100.2 198.51.100.1 43101
python tools/windowsLinks.py measure tcp $probe build/dual-tcp4.jsonl --link 3 192.0.2.1 192.0.2.2 43100 --link 7 198.51.100.1 198.51.100.2 43101
```

Each worker binds its local address and sets and checks its outgoing interface using the [IPv4](https://learn.microsoft.com/en-us/windows/win32/winsock/ipproto-ip-socket-options) or [IPv6](https://learn.microsoft.com/en-us/windows/win32/winsock/ipproto-ipv6-socket-options) socket option. The two selected interface indices must resolve to distinct physical LUIDs in the probe. A missing baseline, disappearance, change of identity or counter reset fails the run. The verifier compares each link's cumulative octets in each direction with a lower bound from its controlled traffic, allowing for headers, delayed reporting and other traffic. This check alone cannot establish the route taken by each packet. The control rejects TCP retransmissions and missing UDP data. Remote packet loss needs separate evidence. No remote connection was made on this host.

### Optional trace qualification

Build `procglass_windows_trace_probe` with a Windows testing preset. It is separate from the desktop and is never installed. `--self-test` launches one local 40 ms child and one short thread. It uses a fake controller and synthetic ETW records carrying the child's real process and thread IDs. Synthetic thread trials exercise reordered events, missing and duplicate boundaries, overlapping lifetimes, TID reuse, interval cutoffs and local overflow. No arguments or an unknown option prints usage and returns 2 without starting a trace.

Only on a machine authorized for system tracing, run the probe with `--arm` while the parallel build and short-worker workload are running. This requests ten seconds of system-wide process, thread and context switch events. Ctrl+C requests an early stop. The probe prints its unique session name before starting. It does not change privileges or reuse a logger. A failed start leaves other sessions alone. The [system trace provider](https://learn.microsoft.com/en-us/windows/win32/etw/configuring-and-starting-a-systemtraceprovider-session) can require additional permissions even for an account allowed to control ordinary sessions.

With `--arm`, the consumer counts headers and payload lengths without retaining any records. It distinguishes process starts and exits from rundown. No process names, command lines or file paths are decoded or saved. The controller checks the actual [kernel buffer pool](https://learn.microsoft.com/en-us/windows/win32/api/evntrace/ns-evntrace-event_trace_properties) at startup, every 100 ms and on stop. A reading above 4 MiB, lost events, lost real-time buffers, a failed query, a clock discontinuity or an early stop invalidates the run. The pool can change between checks. The output separates user and kernel CPU charged to the probe from the kernel buffer high-water mark. It excludes CPU charged to other processes. There is no local event queue.

The alternative `--arm-worker` starts the same bounded session and one local 40 ms worker. It keeps both handles until the trace drains. The worker check uses only the fixed identity fields of classic [process](https://learn.microsoft.com/en-us/windows/win32/etw/process-typegroup1) and [thread](https://learn.microsoft.com/en-us/windows/win32/etw/thread-typegroup1) start and end records. The event header can name the creator. It holds only the expected IDs and four matched timestamps, discarding other identities immediately. It requires the process start to fall within the QPC bounds of process creation, the matching thread lifetime to fit inside the process lifetime, and the process end to precede the observed exit. Duplicate boundaries, truncated or unsupported lifetime schemas, missing start or stop, an unsuccessful child exit, lost data or an invalid clock all fail the check. No IDs are printed.

The explicit `--arm-series` mode runs two phases of ten independent ten-second sessions. The first session of each phase counts events only. The other nine also check the controlled worker. Each session must stop and its unique name must disappear before the probe proceeds. A failure or Ctrl+C ends the series. Only the probe requires permission to trace. Launch the comparison workload separately under an ordinary account. Output goes to a new `etw-qualification-<probe PID>.txt` beside the executable and includes session names and aggregate statistics. CPU times are per-trial deltas. Peak working set is the high-water mark for the whole probe process to that point.

Use `--arm-compare` for the [thread workload and provider comparison](#etw-provider-comparison). The same report and failure rules apply. There are four rotations of four ten-second trials. Profile 0 runs the workload without opening a trace. Profile 1 requests process lifetimes, profile 2 adds threads, and profile 3 adds context switches. The controller checks the child's process lifetime for each live profile and the initial thread for profiles 2 and 3. It also checks for unexpected thread and scheduler events when those flags are disabled.

Beginning with 0.16.16, the controller fixes a ten-second QPC window immediately before requesting the session. `events`, `payload_bytes`, `first_ms` and `last_ms` cover all delivered records. The lifetime and switch counters and identity checks use event timestamps in the half-open window. `outside_window` and `outside_switches` count records and switches excluded by time. The window includes session startup, so a successful check establishes coverage for the controlled workers launched after subscription. It cannot establish complete coverage of all ten seconds.

On this host the read-only `root/wmi` class definitions showed the same leading fields in versions 2 through 4. In a process record the pointer-sized key precedes the PID. A thread record starts with the PID and TID. The local version 3 disk schemas describe an issuing TID and an IRP in both initialization and completion events. None of the 17 `TcpIp*` or eight `UdpIp*` classes examined supplied an interface index, LUID or GUID. The self-test checks both pointer widths with synthetic payloads and genuine child handles. The live trials below exercise process and thread delivery. This diagnostic supplies no process-to-device joins.

### Live ETW qualification

Windows 11 Pro x64 build 26200, `windows-clang-release` 0.16.15, 2026-12-15. Both `--arm` and `--arm-worker` returned access denied (5) with the ordinary token. No ProcGlass session remained visible. Only the standalone probe and its own short child ran elevated in the subsequent series. The build, samplers and independent worker harness ran at ordinary integrity. The first ten sessions ran without a deliberate workload. The next ten overlapped six successive clean six-way builds and the 20-worker cadence fixture. Use `--arm-series` on a permitted account and begin the [cadence comparison](#windows-process-cadence) in a separate terminal around second 104. Use a fresh build directory per repetition.

| [Per-trial data](windows-etw-0.16.15.csv) | Baseline | Build and workers |
| --- | ---: | ---: |
| Completed sessions | 10 / 10 | 10 / 10 |
| Controlled child and initial thread matched | 9 / 9 | 9 / 9 |
| Total events | 362,216 | 883,366 |
| Context switches | 292,377 (80.7%) | 797,941 (90.3%) |
| Starts / exits, all processes | 89 / 89 | 1,361 / 1,364 |
| Probe kernel / user CPU ms per requested second | 11.21 / 1.09 | 11.47 / 1.08 |
| Peak observed kernel pool KiB | 2,176 | 2,112 |
| Process working set high-water mark KiB | 12,180 | 12,244 |
| Lost events / real-time buffers | 0 / 0 | 0 / 0 |

All 20 clock checks passed and every stopped session returned `ERROR_WMI_INSTANCE_NOT_FOUND` on a query by its unique name. No lifetime schema was skipped in the 18 worker checks. The worker spends 40 ms asleep, with additional creation and shutdown time. The comparison covers its process and initial thread only. Background processes can start before or exit after the recorded interval, so totals alone cannot prove lifetime completeness.

In every trial the last raw event timestamp fell roughly 100–139 ms beyond the reported elapsed time at the controller's stop request. The table counts all delivered events including session boundaries, and CPU includes startup and teardown divided by observed time to the stop request. These figures include the fixed costs of the ten-second trials. Use event timestamps to exclude the tail when joining to a selected interval. The high fraction of context switches prompted the comparison below.

The ordinary sampler stayed active. Six more clean builds without tracing followed the six that overlapped the trace. Median end-to-end harness time including configure, build and the 20 short workers was 16.27 s with tracing and 16.99 s without. All traced runs came first, so these numbers cannot isolate tracing cost. The 500 ms process sampler recovered 43.31% of worker CPU with tracing and 42.73% without. At 100 ms it recovered 82.32% and 82.83%. The sampler used no ETW data. Its aggregate CPU history covered 86,150 of 86,162 ms and 84,535 of 84,552 ms respectively during the traced workloads. Those independent workers were load generators, separate from the 18 lifetime matches.

### ETW provider comparison

Windows 11 Pro x64 build 26200, `windows-clang-release` 0.16.16, 2026-12-15. Each profile ran once in each position. Every trial launched the same 40 ms child and created 1,250 short threads inside the probe, one at a time in groups of up to 16 per 100 ms poll. Each thread returned immediately. The controller bracketed creation and observed termination with QPC, validated the original handle and exit code, then released the handle to allow ID reuse. The consumer retained only start and end timestamps and TIDs for threads in the probe, with space for 2,564 boundaries. The test rejected overflow. No thread IDs were written to the report.

After the consumer drained, the probe sorted observations by thread ID and timestamp. Each independent creation-to-exit interval had to contain exactly one ordered start and end for its TID in the probe process. Two intervals for the same TID had to be disjoint. The handle intervals supply ground truth for this check. A recorder for arbitrary applications would have to reconstruct lifetimes from the event stream alone.

| [Four trials per profile](windows-etw-0.16.16.csv) | 0 · Untraced | 1 · Processes | 2 · Processes and threads | 3 · Including switches |
| --- | ---: | ---: | ---: | ---: |
| All delivered events | 0 | 3,954 | 39,712 | 482,940 |
| Inside the ten-second windows | 0 | 892 | 24,393 | 460,193 |
| Excluded by event timestamp | 0 | 3,062 | 15,319 | 22,747 |
| Context switches inside the windows | 0 | 0 | 0 | 436,070 |
| Controlled child process matches | — | 4 / 4 | 4 / 4 | 4 / 4 |
| Controlled initial thread matches | — | — | 4 / 4 | 4 / 4 |
| Short threads matched | — | — | 5,000 / 5,000 | 5,000 / 5,000 |
| Short threads reusing a TID in the same trial | 464 | 393 | 629 | 484 |
| Probe kernel / user CPU ms per second | 13.21 / 6.22 | 20.22 / 6.22 | 23.74 / 6.61 | 20.21 / 8.94 |
| Peak observed kernel pool KiB | 0 | 2,048 | 2,048 | 2,048 |

All 12 traces stopped cleanly. The clocks stayed aligned with no reported ETW event loss, real-time buffer loss, local overflow or skipped lifetime schemas. Across the two thread-enabled profiles, 1,113 of 10,000 short threads reused a TID within a trial. All matched. This tests repeated TIDs within one process. It leaves concurrent process families, PID reuse and TID reuse across different processes untested.

**Use process and thread events for lifetime recording.** Omitting switches reduced the in-window event count by 94.7% in this workload and preserved all controlled matches. Reserve switches for execution timelines. A CPU saving was not established. The probe averaged 30.35 CPU ms/s with process and thread tracing and 29.14 ms/s with switches. These totals include the thread workload, polling, session startup and drain through the CPU reading. They exclude the final sort and comparison, child CPU and costs charged elsewhere. Four short trials with coarse CPU accounting and different background activity cannot resolve a small difference. The whole probe reached a peak working set of 12,340 KiB.

### Event-only lifetime reconstruction

The Windows collector's `TraceLifetimes` consumes normalized process and thread boundaries from one bounded QPC window. It needs no reference handles, process snapshots or launch timings. After the consumer drains, it orders events by ID and timestamp. A process generation is identified by its PID and observed start. TIDs are checked across processes. At a given tick the owner lookup requires a complete thread interval inside one complete generation of the PID in the thread payload. A pre-existing process with no observed start can therefore have recorded threads without an established owner. Intervals include their start and exclude their end.

Boundaries with tied timestamps for one ID, conflicting starts, mismatched owners and missing ends cannot establish a pair. A known loss interval discards events inside it and breaks every pair crossing it, even when reported out of order. Fresh starts and ends after the gap establish new lifetimes. If the time of a loss is unknown, the entire affected recording is unusable for joins. The next recording starts empty.

The recorder preallocates space for 131,072 fixed-size boundaries, 65,536 resulting intervals and 256 reported gaps, about 4.5 MiB on Windows x64. Exceeding either input limit invalidates the recording. Storage is reused on reset. Results are borrowed only during synchronous queries after finalization. Run `ctest --preset windows-clang-headless-release -R windows.trace-lifetimes` for deterministic checks including capacity, PID and TID reuse, event ordering, gaps and recovery.

### Live lifetime reconstruction

On a machine authorized for tracing, run the standalone Clang Release probe with `--arm-reconstruct`. It requests only process and thread events. The command runs up to eight ten-second sessions and stops on a failure or Ctrl+C. Each session launches 100 short copies of the probe in pairs, plus 1,250 short threads in the controller. The children inherit the probe's permission level. Use the same aggregate report location as `--arm-series`. No event payload, PID, TID, process name or command line is written to the report.

The consumer records system-wide start and end boundaries in two bounded instances of `TraceLifetimes`. Neither instance sees the reference IDs or handle timings. After the stream drains, the second copy receives a deliberate gap from second two up to second three. Both copies are then finalized. The controller checks each observed child and initial thread against the original handles and QPC brackets. The handles were checked and closed during the workload so IDs could be reused. Each child must resolve to its own process generation. For the controller threads, the test requires a correct thread lifetime with unresolved process ownership because the controller predates the session.

The comparison requires the second copy to preserve all controlled child joins before the gap, reject every affected generation and recover all complete child generations after the gap. A final untimed loss report must clear every result in that copy. The deliberate gap tests reconstruction using real records. It does not create kernel buffer pressure or establish when a genuine lost event occurred. A native ETW loss stops the trial before any joins are accepted.

Windows 11 Pro x64 build 26200, `windows-clang-release` 0.16.18, 2026-12-16. The ordinary token returned access denied (5) before launching any workers. The elevated diagnostic completed [eight live trials](windows-etw-0.16.18.csv) with 98,572 events delivered, 30,073 outside the requested windows and 19,512 complete process or thread intervals reconstructed across the system. The checks below apply only to the independently observed workloads.

| Check | Result |
| --- | ---: |
| Controlled child and initial thread mapped to the right process generation | 800 / 800 |
| Reused child PIDs within one session | 1 |
| Initial TIDs reused across different child PIDs | 6 |
| Short controller threads matched with unresolved process generation | 10,000 / 10,000 |
| Controller threads reusing a TID in the same session | 2,618 |
| Earlier child joins preserved in the gap replay | 256 / 256 |
| Affected child joins rejected | 144 / 144 |
| Later child joins recovered | 400 / 400 |
| Copies cleared after an untimed loss report | 8 / 8 |

The reused PID occurred in trial six. One observation gives limited evidence about real PID reuse. Deterministic tests exercise multiple orderings and conflicts independently. The trials had no skipped lifetime schemas, overflows, observed clock failures or reported ETW event or buffer losses. Every session was queried after stopping and was gone.

Peak observed kernel pool was 2,048 KiB and peak probe working set was 12,848 KiB. Median time to finalize both copies together was 0.548 ms across eight sessions (0.537–0.622 ms). The probe averaged 55.40 kernel and 13.41 user CPU ms/s over 80.387 seconds to the stop requests. This includes launching the workers and running the controller threads, plus trace teardown. It excludes child CPU, finalization and reference verification. The figures measure this diagnostic workload only.

### Physical disk event correlation

`TraceDiskIo` pairs classic version 3 [read and write starts](https://learn.microsoft.com/en-us/windows/win32/etw/diskio-typegroup2) with [completions](https://learn.microsoft.com/en-us/windows/win32/etw/diskio-typegroup1). The reference Windows 11 build's `root/wmi` schema specifies pointer-sized IRP fields in both payloads. The decoder uses the recorded pointer width and payload issuing TID. It ignores flushes, file objects, file names and other opcodes. Physical bytes, disk number, disk-relative offset and completion time come from the completion record.

A join requires one unambiguous preceding start for the same nonzero IRP, matching direction, agreement between both issuing TIDs and a complete thread and process generation at issue time. Sorting by IRP and QPC before pairing handles reordered deliveries and sequential IRP reuse. A completion after the thread exits can still belong to that thread. An unresolved completion contributes to physical totals without acquiring a process owner. A disk number is meaningful only while its independently checked device binding remains stable.

Storage is capped at 65,536 disk records including starts, in addition to the lifetime limits. The normalized input and output buffers together fit within 16 MiB. A failed clock, unsupported schema, lost records, overflow or invalid binding invalidates the trial. The regular physical disk counters remain independent. Run `ctest --preset windows-clang-headless-release -R windows.trace-disk` for synthetic decoding, correlation and loss tests.

### Live physical disk qualification

**Result.** On Windows 11 Pro x64 build 26200 with `windows-clang-release` 0.16.20, 2026-12-16, all 16 direct read and write comparisons matched the expected disk, direction, issuing thread and process generation down to the last 512-byte sector. All four flushed buffered writes matched too. The workers read back 24 MiB from buffered files without a physical read of any test-file sector. Both modes verified the contents of every block.

| Workload across both disks | File bytes requested | Physical bytes in the file extents | Bytes attributed to the expected worker |
| --- | ---: | ---: | ---: |
| Direct reads | 48 MiB | 48 MiB | 48 MiB |
| Direct writes | 48 MiB | 48 MiB | 48 MiB |
| Buffered rereads | 24 MiB | 0 | 0 |
| Buffered writes with explicit flush | 24 MiB | 24 MiB | 24 MiB |

[All 24 comparisons](windows-etw-disk-transfers-0.16.20.csv) used the same disk binding and direction for the physical ETW and raw PDH counters. Every pair agreed exactly on this run. Counter windows were 8.475–8.541 seconds, measured between the midpoints of two counter queries inside each ten-second trace. These windows included all controlled transfers. Small differences are possible if other requests complete during a counter query. In the CSV, `exact` compares requested file bytes to physical coverage. Zero on a buffered read means the file read succeeded without the corresponding physical traffic.

| Disk and direction | ETW completion bytes | PDH byte delta | Verified worker data bytes |
| --- | ---: | ---: | ---: |
| Disk 0 · read | 25,166,848 | 25,166,848 | 25,165,824 |
| Disk 0 · write | 40,142,336 | 40,142,336 | 37,748,736 |
| Disk 1 · read | 25,239,552 | 25,239,552 | 25,165,824 |
| Disk 1 · write | 59,897,856 | 59,897,856 | 37,748,736 |

The extra 24,617,472 physical bytes fall outside the controlled data comparison. They can include metadata, other processes and writeback. No file names were collected to subdivide them. The 710 unresolved completions below use the full recording windows and count requests, so they cannot be equated to this byte difference.

**Coverage and limits.** Across [six sessions](windows-etw-disk-trials-0.16.20.csv), all 3,281 in-window physical completions had an unambiguous corresponding start and matching issuer TID. Of these, 2,571 had a complete process and thread lifetime at issue. The other 710 lacked a proven owner. A process already running when capture starts or still alive when it ends can be unresolved. None of the controlled data was attributed to the wrong generation or left unresolved. These results qualify the physical issuer for the tested synchronous transfers. They do not establish which application originally dirtied pages later written by a different thread.

All clocks aligned. No event loss, real-time buffer loss, unsupported read/write schema, local overflow or binding change was observed. All six sessions stopped and disappeared. The kernel buffer pool peaked at 2,048 KiB and the probe working set at 17,812 KiB. The controller used 11.64 kernel and 2.33 user CPU ms/s to the stop requests, including drain but excluding the child processes and final correlation. A normal token received access denied before any test files were created.

**Reproduction.** Build `procglass_windows_trace_probe` with a Windows testing preset. First run `--disk-check C E` to print the physical number and cluster size for each drive. Substitute two uppercase drive letters for fixed NTFS volumes on distinct physical disks, each with a single [volume extent](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-ioctl_volume_get_volume_disk_extents) and at least 1 GiB available. The tested host mapped C to disk 1 and E to disk 0. Both had 4 KiB clusters. On a machine authorized for tracing, run `--arm-disk C E` with permission to create files in both volume roots. The session enables process, thread, disk I/O and disk initialization events. It excludes context switches and file-name providers. Output uses the aggregate report location of `--arm-series`. Exit 1 indicates an incomplete trial and exit 3 indicates completed trials with a direct transfer mismatch.

Each trial launches a separate child per disk. Each child creates a new, exclusively opened, delete-on-close file with a unique name. The children alternate 4 and 8 MiB between disks. Each writes 64 KiB blocks, reads them back, compares the data and flushes before close. Trials 1, 2, 4 and 5 use [unbuffered I/O](https://learn.microsoft.com/en-us/windows/win32/fileio/file-buffering) with write-through. Trials 3 and 6 use ordinary buffering. Total file writes are 72 MiB. The probe never writes raw devices. All twelve files were confirmed gone.

The controller compares reconstructed ownership against the original child handles and operation times. Each child checks the [NTFS file extents](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-fsctl_get_retrieval_pointers) after writing and again after flushing. It converts logical clusters to disk offsets using cluster size and the volume's physical starting offset. The verifier intersects completed byte ranges with those extents, checks the issuer at initiation and counts distinct 512-byte sectors to detect duplicate coverage. The hardware sampler supplies independent counters and binding generations. Device identity, counter regression and rebind rejection have synthetic coverage. Live hot-plug and forced kernel loss remain unqualified. The [boundary](#live-boundary-checks) and [writeback](#asynchronous-writeback) experiments below address long-lived issuers and delayed writes.

### Disk attribution at recording boundaries

For a process or thread alive at a recording edge, [process rundown](https://learn.microsoft.com/en-us/windows/win32/etw/process) and [thread rundown](https://learn.microsoft.com/en-us/windows/win32/etw/thread) supply observations of live IDs. The collector tags each such endpoint. A startup observation establishes a generation key only within that session. It supplies no creation time for joining across sessions. A stop observation does not imply exit.

Windows enumerates processes and threads separately. An issuing thread can resolve to its process only where the two observed intervals overlap. Differing enumeration times are allowed at an edge only when both records on that edge are rundown. A thread cannot bridge a real PID reuse. Missing observations, conflicts and gaps remain unresolved. The collector can accept lifetime evidence during a bounded drain after the requested disk window. It still excludes physical requests and completions outside that window. The original `--arm-disk` trials used full birth and exit events only.

#### Live boundary checks

Windows 11 Pro x64 build 26200, `windows-clang-release` 0.16.22, 2026-12-16. Run `--arm-disk-edges C E` on the two permitted [test volumes](#live-physical-disk-qualification). Four ten-second recordings use two controlled workers and two fresh delete-on-close files each. Pre-existing workers wait for the first counter sample. Surviving workers stay alive until after the session is stopped and drained. The controller checks both process and initial thread against the original handles. It accepts lifetime evidence for up to one additional second during shutdown, with the original ten-second cutoff for disk events.

| Worker relative to the recording | Workers | Direct reads | Direct writes | Correct disk and issuer |
| --- | ---: | ---: | ---: | ---: |
| Started before, exited during | 2 | 8 MiB | 8 MiB | 4 / 4 |
| Started during, exited after | 2 | 16 MiB | 16 MiB | 4 / 4 |
| Alive across both edges | 2 | 8 MiB | 8 MiB | 4 / 4 |
| Started and exited during | 2 | 16 MiB | 16 MiB | 4 / 4 |

[All 16 comparisons](windows-etw-boundary-transfers-0.16.22.csv) matched the test-file sectors, direction, thread and process generation. Physical ETW and PDH totals agreed for each device and direction. The [four sessions](windows-etw-boundary-trials-0.16.22.csv) resolved an issuer for all 3,252 in-window physical completions. Of these, 2,419 relied on rundown evidence. Only the controlled file data had independent ownership checks. This run cannot establish ownership for the unresolved traffic from the earlier sessions.

No ETW loss, clock failures or overflows were reported. The kernel buffer pool peaked at 2,048 KiB and the process working set at 17,888 KiB. No sessions or files remained. Without trace permission the waiting child was released without doing file I/O.

### Asynchronous writeback

**The physical issuer can differ from the application that wrote the file.** The original writer was known from the controlled workload. No disk event in these trials provided a link back to the application that originally dirtied a cached page. A physical contributor list should label the issuing process, leave unresolved transfers unassigned and keep the independent device totals. Attributing cached writes to their logical origin would require separate evidence.

Windows 11 Pro x64 build 26200, `windows-clang-release` 0.16.23, 2026-12-16. Run `--arm-writeback C E` with the [same two-volume prerequisites](#live-physical-disk-qualification). Six ten-second trials alternate 4 and 8 MiB cached files between disks. Each mode runs twice. The fixture verifies written data by reading it back and checks the physical extents before and after the flush. There are 72 MiB of file writes in total. The [Windows cache manager](https://learn.microsoft.com/en-us/windows/win32/fileio/file-caching) can defer physical writes. A final [explicit flush](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers) establishes a separate observation period.

| Mode | Writer and file holder | First physical issue after last write returned | Physical writes before explicit flush | Physical writes during explicit flush |
| --- | --- | ---: | ---: | ---: |
| 1 | Writer held the file open and waited | 801–3,012 ms | 24 MiB | 0 |
| 2 | Writer exited and holder flushed immediately after readback | 3.7–6.1 ms | 0 | 24 MiB |
| 3 | Writer exited and holder waited before flushing | 27–1,200 ms | 24 MiB | 0 |

In modes 2 and 3 the holder created a new empty delete-on-close file. The writer inherited just the file and an anonymous measurement mapping. The holder checked the writer's original process and thread handles and waited for exit before verifying the contents. All 48 MiB in those modes were issued **after writer exit**. In the immediate flush control the holder's issuing thread accounted for all 24 MiB. In the two delayed modes the fixture waited about 5.9 seconds. All 48 MiB had already been issued by other threads before the final flush. These other joins used rundown evidence. No controlled data was issued by the original writing thread. The measurements do not identify a particular Windows service or establish that every other thread belongs to a different process.

[Per-file observations](windows-etw-writeback-transfers-0.16.23.csv) classify each request by issue time and separately by the matched generation and TID. Times are milliseconds relative to the final buffered write returning. `writer_bytes` and `holder_bytes` refer to the specific controlled threads, with the writer tested first when they coincide. `other_bytes` includes other resolved issuers. `after_exit` overlaps those categories. The original owner is never inferred from the file offset or timing. The workload covers delayed cached writes and explicit flushes. It does not test overlapped application I/O or general origin tracking for shared or memory-mapped files.

[Six sessions](windows-etw-writeback-trials-0.16.23.csv) recorded 853 in-window completions. All had a resolved physical issuer and 778 relied on rundown evidence. All 12 files had full unique sector coverage and zero physical readback bytes. Independent disk counters and physical ETW totals agreed across all 24 device and direction comparisons. No event loss, clock failures or overflows were reported. Peak kernel pool was 2,048 KiB and peak probe working set was 17,748 KiB. All sessions closed and the temporary files were removed. Exit 3 flags incomplete physical coverage or an unresolved test-file write.

## Windows client history capacity

Windows Clang headless Release, 2026-12-16. The workload ranking test appended five minutes of synthetic VRAM snapshots for 19 processes on one adapter. It published once after ten samples and again at five minutes. Each value carries the PID and a distinct byte count. The check reads every retained value, then forces early wrap with 33 observations of 2,048 clients, expires the writer and checks both readers.

| Period | Retained values in 0.16.33 | Retained values in 0.16.34 | Append and two publications, before → after |
| --- | ---: | ---: | ---: |
| 100 ms | 8,189 of 57,000 | 57,000 of 57,000 | 979 → 1,503 µs |
| 500 ms | 8,189 of 11,400 | 11,400 of 11,400 | 397 → 481 µs |

The original 8,192-value buffer fit 431 complete observations. The new [history limits](../architecture/0001-history-and-presentation.md) raise the combined GPU and VRAM value storage per adapter and owner from 384 KiB to 2 MiB at 100 ms or 512 KiB at 500 ms when both streams have clients. The figures exclude frame headers. Each timing is one run including first allocation. This checks retention only. R-088 measures source freshness and R-090 covers resident costs.

### Five-minute contributor replay

Windows 11 x64 build 26200, 2026-12-16, 0.16.42. Run `capture.windows-attribution-replay` with CTest. The [fixture](../../tests/WindowsAttributionReplayTest.cpp) feeds two jobs and their workers through the portable capture and publication path. The alternating inputs have different CPU time, working sets, disk directions and network directions. The network clock trails process sampling by 3 ms. Dedicated memory snapshots arrive at the next scan. Synthetic engine measurements alternate once a second. They test interval handling only.

| Target period | Scheduled process intervals | Correct CPU, RAM, disk and network winners per stream | Verified VRAM winners | Verified engine windows | Warm C++ allocations |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 3,000 | 3,000 | 3,000 | 300 | 0 |
| 500 ms | 600 | 600 | 600 | 300 | 0 |

A second pass at each cadence introduces a 50 ms difference between the awake and elapsed clocks halfway through recording. One interval is missing from each process stream. The next VRAM snapshot has no preceding continuous scan to establish a lifetime. Its client is unresolved. The affected engine window is unavailable. CPU totals and I/O bytes exclude the gap. Mean observed working sets use the covered duration. Reopening after all workers exit recovers every retained point. Advancing the producer beyond retention leaves the earlier publications unchanged.

The counter covers ordinary C++ allocations in the single-threaded capture, publication and point queries after 20 intervals at fixed load. It excludes the separate held publication, native sources, process discovery, renderer and shell. These deterministic results do not establish native delivery latency or source freshness.

## WDDM process counters

Windows Clang Release 0.16.5, 2026-12-15. An RTX 3080 Ti with NVIDIA 616.64 exposed both Windows counter sets. At discovery, [GDI adapter enumeration](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/nf-d3dkmthk-d3dkmtenumadapters2) matched the adapter LUID to its NVML catalog slot by PCI bus, device and function. This implementation supports unambiguous single-node adapters on PCI domain zero. It rejects physical indices other than zero and does not infer a match from adapter order. Multiple boards, linked adapters and driver replacement were not tested natively.

For GPU Engine Utilization Percentage, the observed Timer100Ns counter gives running time and elapsed time in matching units. Divide the change in running time by the change in elapsed time for one engine on one adapter and process lifetime. Use the [busiest engine](https://devblogs.microsoft.com/directx/gpus-in-the-task-manager/) per process to avoid adding overlapping activity. Reject reset, invalid, over-100% and late deltas. Dedicated Usage is a separate instantaneous byte count. Shared Usage, process commit and NVML device totals are excluded. Both rankings require a matching process lifetime bracketing the observation. Activity and dedicated-memory tooltips expire after two and four seconds respectively. Missing counters and failed joins never become measured zero.

The recorder polls at process deadlines without adding timer wakes. Each counter array is bounded at 1 MiB. Keep two sets of up to 8,192 engine readings and up to 2,048 positive clients per adapter and metric, flagging omissions. The existing per-adapter archive evicts whole observations at five minutes or 16,384 activity and 8,192 memory records. A warmed Release probe measured 0.386–0.452 ms wall time per combined poll over 12 calls after a 0.729 ms first call. It observed 280 engine rows and 19 positive memory records. 42 engine rows could not be matched to sampled processes.

Build `procglass_windows_gpu_probe` with `windows-clang-release`. Start the probe, then immediately run two copies with `--exercise` and `--allocate`. The first performs Direct3D 11 render-target clears and copies. The second clears one 256 MiB texture and holds it for nine seconds. Compare the two worker PIDs with `Get-Counter` for the two counter sets. The probe prints only its matching worker samples.

| Process on slot 0 | ProcGlass | Separate PowerShell Get-Counter run during the same workload |
| --- | --- | --- |
| Render and copy | 13.51–13.79% in seconds 4–8, 44,883,968 dedicated bytes | 12.63–13.81%, 44,883,968 bytes |
| Allocation | No positive activity in the ranked samples, 279,769,088 dedicated bytes | 0% over four intervals, 279,769,088 bytes |

The two polls had independent timestamps. Earlier startup samples for the active worker were 8.77% and 9.92%. A process can use multiple engines and share allocations with other clients. NVML busy time and memory include different scopes, so differences against their sums do not quantify unattributed work.

### WDDM timestamp recovery

On 0.16.63 a [controlled replay](../../tests/WindowsGpuClientsTest.cpp) measured engine activity through tick 200, repeated that timestamp three times and replayed ticks 125 and 150. The old code accepted tick 150 as a measured idle interval. It had cleared the timestamp on the first regression and used the next old reading as a baseline. A dedicated-memory sequence of 9, 3, 4 could likewise publish 4 as new.

Version 0.16.64 preserves the largest engine timestamp for a continuous sequence and rejects two rows claiming the same engine, adapter and process lifetime. It takes two fresh unique readings to recover an engine rate. The replay verifies both 100% and measured idle after recovery. Dedicated memory needs one newer timestamp. A backward clock adjustment can leave a gap until timestamps catch up. No new history or scratch storage is required.

Windows Clang headless Release on build 26200 passed the focused test 20 consecutive times. The live Direct3D probe recorded seven positive engine windows of 992–1,009 ms for the copy worker and 17 memory readings per worker. The [resident allocation trial](#resident-dedicated-memory-snapshots) matched 40/40 changes at 100 ms and 10/10 at 500 ms. A second reader verified 42 and 12 snapshots after exit. These trials did not force a native clock rollback, reset the driver or replace an adapter. The five-minute and R-005 results above used 0.16.63.

### GPU counter timing trials

Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64, MSVC headless Release 0.16.35, 2026-12-16. Build the opt-in `procglass_windows_gpu_probe` and `procglass_windows_gpu_counters` targets. Run `python tools/windowsGpu.py output.csv --period 100 --pairs 10` twice, then use `--period 500 --pairs 5` with a new output path each time. The SDK target uses `d3dkmthk.h` and the installed GPU Engine counter 2 and GPU Process Memory counter 4 registrations. No trace, elevation or background service is required.

Two independent D3D11 processes reported their PIDs and full adapter LUID. Each logged QPC submission and completion and [GPU timestamps checked for discontinuities](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ns-d3d11-d3d11_query_data_timestamp_disjoint). Workers alternated 180 full-screen draws, 180 compute dispatches, 350 copies, a 64 MiB allocation held until the next command and 1,200 dispatches under heavy load. The last case stresses high occupancy without assuming saturation. A separate phase alternated idle and overlapping render and compute. Query order rotated each time. [Raw timing and charge logs](windows-gpu-counters-0.16.35.csv) include the worker timestamps, busiest node, running-time delta, source elapsed ticks, dedicated bytes and observation costs. A zero elapsed field and negative fraction indicate an unusable delta. The direct query has no memory reading.

| Trial | Samples | PDH p50 / p95 µs | [PerfLib batch](https://learn.microsoft.com/en-us/windows/win32/api/perflib/nf-perflib-perfquerycounterdata) p50 / p95 µs | Direct p50 / p95 µs | PDH elapsed range, ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ms A | 120 | 444 / 516 | 241 / 370 | 30 / 35 | 97.1–107.2 |
| 100 ms B | 120 | 439 / 519 | 269 / 408 | 31 / 36 | 57.9–198.6 and one repeated timestamp |
| 500 ms | 60 | 504 / 535 | 272 / 435 | 36 / 38 | 496.7–506.2 |

PDH and PerfLib scanned 345 rows per query. All matched a PID in the snapshot. Only the two controlled process lifetimes were checked against held handles. Direct WDDM queried 14 nodes for each held process and excluded client discovery, process opens and memory. Both raw running-time deltas matched PDH on all 300 samples with the same observed 100 ns units. Direct elapsed times use per-node QPC midpoints. Trial B had an overlap overrun followed by a 2.5 ms catch-up read. PDH and PerfLib repeated their timestamps there. An earlier 500 ms attempt stopped at a failed PerfLib batch after 16 intervals. The tool now reports such failures as gaps. The table covers the three complete runs.

| Activity check | PDH and PerfLib, 100 ms | Direct, 100 ms | Each reader, 500 ms |
| --- | ---: | ---: | ---: |
| Correct render winner | 25/40 | 25/40 | 10/10 |
| Correct compute winner | 32/40 | 33/40 | 5/10 |
| Correct copy winner | 31/40 | 31/40 | 10/10 |
| Correct heavy compute winner | 3/40 | 3/40 | 0/10 |
| Both workers measured idle | 16/20 | 17/20 | 4/5 |
| Both workers positive in overlap | 15/20 | 15/20 | 4/5 |

All single-worker bursts finished before the following read. The heavy GPU timestamps spanned 73.8–85.0 ms in the two fast runs, but 35 of those 40 active workers had zero running-time delta. Even at 500 ms the final ten heavy bursts credited the idle peer. A fresh query timestamp cannot establish fresh execution attribution. Keep the one-second engine estimate and leave the 100 ms activity target open. The two batch readers agreed on both workers’ dedicated bytes at all 300 samples. Every alternating allocation switched the larger reading by exactly 67,108,864 bytes (40/40 at 100 ms, 10/10 at 500 ms). This qualifies the memory snapshot independently on this system. Other drivers, adapter replacement and native driver reset remain unverified.

### WDDM command counts

Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64 with hardware scheduling enabled, MSVC headless Release 0.16.78, 2026-12-16. The [D3D11 workers](#gpu-counter-timing-trials) ran with the same driver settings throughout. Build the two opt-in GPU probe and counter targets with Windows SDK 10.0.26100.0. The comparison requires the WDDM 3.1 node selector and a single physical adapter per LUID.

```powershell
python tools/windowsGpuNodes.py fast.jsonl.gz --period 100 --pairs 10
python tools/windowsGpuNodes.py normal.jsonl.gz --period 500 --pairs 5
python tools/windowsGpuNodes.py docs/performance/windows-gpu-nodes-0.16.78.jsonl.gz --replay
python tests/WindowsGpuNodesTest.py
```

[Raw observations](windows-gpu-nodes-0.16.78.jsonl.gz) include a baseline, two held PIDs, the adapter LUID, QPC bounds, worker commands and independent GPU clocks. Each read queried 14 nodes per worker, alternating the order of [PROCESS_NODE and PROCESS_NODE2](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/ne-d3dkmthk-d3dkmt_querystatistics_type). Each node records the QPC midpoint, raw running time, render command submissions and completions, then client render DMA submissions and completions. All five counters agreed between selectors at every one of the 244 measured steps. Query costs exclude discovering clients and opening handles. Both workers remained identifiable throughout.

| Period | Steps | PROCESS_NODE p50 / p95 µs | PROCESS_NODE2 p50 / p95 µs | Running time winner | Command count winner |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 162 | 31.2 / 84.9 | 29.8 / 84.5 | 49/80 | 79/80 |
| 500 ms | 82 | 35.5 / 90.2 | 34.0 / 90.6 | 25/40 | 40/40 |

The last two columns cover alternating draws, dispatches, copies and heavy dispatches with one idle peer. A winner must beat the other worker in the same interval. Replay computes each node’s running fraction over its own elapsed time, rejects fractions above one and compares each worker’s busiest node. It checks [packet counters](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/ns-d3dkmthk-d3dkmt_querystatistics_packet_information) for resets before summing deltas. A 155 ms heavy command and a 291 ms render and compute pair overran the 100 ms period. Both remain misses in their respective groups. Of the 19 timely heavy bursts at 100 ms, all 19 had zero running time for the active worker. Both workers showed positive running time in 8/10 overlap trials at 100 ms and 5/5 at 500 ms. Both read zero in 11/12 and 7/7 idle trials.

The timestamp-only control submitted no draw, dispatch or copy. Across 30 comparisons against a worker doing over 10 ms of measured GPU work, both workers submitted and completed exactly one render command packet each. The control’s GPU timestamps differed by less than 2 µs. Releasing the previous texture also produced commands on the supposedly idle side of 28/30 allocation changes. Client render DMA counts never advanced. A command count can distinguish an active queue from an empty one, but it cannot rank engine time. The desktop continues to use the one-second estimate and independently timed dedicated memory.

### Resident dedicated memory snapshots

Windows Clang headless Release 0.16.36, same machine and driver, 2026-12-16. Build `procglass_windows_gpu_probe`. Run `python tools/windowsGpu.py fast.csv --memory --period 100 --pairs 20 --worker build/windows-clang-headless-release/procglass_windows_gpu_probe.exe`, then repeat with a new filename, period 500 and five pairs. The real recorder ran the hardware clock at 500 ms in both trials. The two workers warmed both devices, trimmed their own allocation caches and alternated holding one additional 64 MiB texture. The reader waited for each process publication, then asked the workers to swap. [Worker and reader log](windows-vram-resident-0.16.36.csv) uses 10 MHz QPC ticks and capture-relative microseconds.

| Target | Correct worker and exact 64 MiB difference | Observed spacing min / median / max | Later worker completion to publication p50 / p95 / p99 | Snapshots recovered after exit including two initial samples |
| --- | ---: | ---: | ---: | ---: |
| 100 ms | 40/40 | 86 / 100 / 113 ms | 195 / 207 / 209 ms | 42/42 |
| 500 ms | 10/10 | 493 / 500 / 506 ms | 992 / 1,000 / 1,000 ms | 12/12 |

The publication delay includes waiting for the next measurement and a subsequent lifetime check. The percentiles use nearest ranks. The query has its own midpoint and rejects repeated or regressing batch timestamps. After both workers exited, a new reader recovered the same lifetime references and bytes and confirmed the processes were absent from the live rows.

In eight-second `procglass_sampler_probe procglass_sampler_probe PERIOD --diagnose` runs, 0.16.35 → 0.16.36 used 438 → 297 ms of process CPU and 118.29 → 102.35 MiB after full publication at 100 ms. At 500 ms the figures were 250 → 63 ms and 51.72 → 51.95 MiB. All four runs had 79 timer wakes. Process churn differed, including 31 → 0 omitted exit handles in the fast runs. Allocations after four scans were 4,361 → 15 and 291 → 639 respectively. These observations cannot isolate a CPU saving or certify stable-load allocations. The R-090 mode comparison remains open.

### Duplicate dedicated memory readings

Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, 2026-12-16. A [replay](../../tests/WindowsGpuClientsTest.cpp) on 0.16.73 ranked three entries for two workers when the first PID appeared again after the second. It reported zero omissions. Adjacent rows could also hide a conflict because the engine list keeps the largest value for a PID. Dedicated memory needs a single valid reading per PID on that adapter.

In 0.16.74 the memory query groups rows by PID in the existing per-adapter buffer. The 2,048-row bound includes invalid and zero readings. A duplicate beyond capacity invalidates a retained match. Only unique positive readings consume history space. A valid zero still establishes coverage. A batch with only rejected rows leaves a gap. The replay now ranks only the unaffected worker and marks two omissions at both cadences. Separate tests cover a conflicting zero, an invalid row, another adapter with the same PID and overflow without allocations.

A local Clang headless Release microbenchmark compared the old and new list reductions on identical shuffled PIDs, excluding PDH, lifetime joins and publication. After 100 warm-up batches, 101 pairs alternated order. At 32 rows with 19 positive values, the median per batch rose from 50 to 263 ns over 4,096 iterations per measurement. At 2,048 positive rows the median rose from 3.9 to 69.8 µs over 32 iterations. Both used the same preallocated 32 KiB buffer per adapter. These timings isolate the extra validation work.

The [native repeat](windows-vram-resident-0.16.74.csv) used the [same two D3D11 workers](#resident-dedicated-memory-snapshots) in Clang headless Release. All 40 fast and ten normal transitions identified the expected worker with exactly 64 MiB more dedicated memory. P50 / p95 / p99 delay from completion to publication was 197.8 / 207.2 / 209.1 ms at 100 ms and 994.2 / 1,001.6 / 1,001.6 ms at 500 ms. A second reader recovered 42 and 12 snapshots after exit, including baselines. With the render and allocation workers, the recorder captured 34 memory rows and seven active engine intervals of 988–1,004 ms. Duplicate input was tested in replay. These trials do not establish native reset behavior, hot replacement or 100 ms engine resolution.

The [steady recorder test](../../tools/windowsSamplerProbe.cpp) observed zero ordinary C++ allocations in all 227 stable intervals at 100 ms and all 43 at 500 ms. Other intervals accounted for 4,052 and 1,013 allocations. Both 40-second recordings published every scan. The two short Clang Release [reopen checks](#following-an-exited-worker-through-tray-reopen) used a private Vulkan desktop with simulated shell callbacks and 32 ms pulses. After worker exit the restored pin and both neighbors identified the expected contributors in all 36 comparisons across the two cadences.

### NVIDIA device and process sampling limits

Windows 11 Pro x64 build 26200, one GeForce RTX 3080 Ti in WDDM mode, driver 616.64, 2026-12-16. NVIDIA describes a device-level [GPU Periodic Sampler](https://developer.nvidia.com/nsight-perf-sdk). The graphics SDK was absent from the checkout and installed NVIDIA tools. Its [download](https://developer.nvidia.com/nsight-perf-sdk/get-started) required an NVIDIA account. No SDK code, runtime or private Linux driver profile was bundled. The ability to collect simultaneous device-wide thread instructions and DRAM bytes across unmodified processes, applicable distribution terms and [ordinary-user permission](https://developer.nvidia.com/ERR_NVGPUCTRPERM) are unverified. No profiling session was opened and no permissions were changed.

The installed driver returned success with `isSupportedDevice = 0` for [NVML GPM](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlGpmFunctions.html). Ordinary [NVML utilization](https://docs.nvidia.com/deploy/nvml-api/latest/api/structnvmlUtilization__t.html) measures percentages of time busy. These fields cannot provide the requested instruction or byte counts. Build the Windows Clang headless Release GPU probe and run `python -B tools/windowsNvidia.py first.csv --phase 0`, then repeat with a different filename and phase 1. Both trials used the same two independent D3D11 worker roles, reversing their order. After eight seconds of cooldown, the probe polled every 100 ms through 30 steps each of idle, alternating compute, copy and render. [NVML sample and worker log](windows-nvidia-samples-0.16.37.csv) keeps gaps empty. Distinct samples returned together share a poll number.

| Phase | Device busy and memory activity timestamps / 120 polls | Median spacing | Worker A / B timestamps | Probe CPU over 12 s | Median board power in last idle second |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0 | 60 | 200.036 ms | 34 / 0 | 297 ms | 37.64 W |
| 1 | 61 | 199.938 ms | 0 / 24 | 391 ms | 58.50 W |

Device timestamp sets matched exactly. Phase 1 included an anomalous 228 µs pair and a worker lasting 112 ms. Phase 0 had no such overrun, yet one worker had no process readings. Neither the device series nor the process lists resolve adjacent 100 ms work. Treat ordinary busy time as a slower independent series. Do not rank SM or memory activity from these process lists, WDDM engine percentages or allocations. Probe CPU includes Python and child communication. Board power includes the desktop and two idle D3D11 contexts. Neither measurement estimates the cost of profiling. R-091 still needs a qualified SDK run, independent magnitude and timing checks, failure tests and costs. R-092 stays gated on that evidence.

### Permission to read NVIDIA performance counters

Windows 11 Pro x64 build 26200, RTX 3080 Ti at PCI `0000:03:00.0`, NVIDIA 616.64, ordinary user, 2026-12-16. The [CUPTI PM Sampling API](https://docs.nvidia.com/cupti/api/group__CUPTI__PM__SAMPLING__API.html) provides a separate way to check the device's profiling capability and access to its counter list. The [Windows diagnostic](../../tools/windowsPmSupport.cpp) initializes the profiler library and requests that list. With no arguments it never enables a PM session, selects metrics, starts sampling or changes driver permissions.

The MSVC headless Debug and Release runs in 0.16.77 returned identical results. A separate call through Python's foreign function interface also reproduced the denial.

| Request | Observation |
| --- | --- |
| CUPTI version and profiler initialization | 130400, success |
| Device support for PM sampling | Supported, including architecture and SKU |
| Size query for the counter availability image | Success, 9,232 bytes requested |
| Read that image into a 9,232-byte buffer | Error 35, `CUPTI_ERROR_INSUFFICIENT_PRIVILEGES` |
| Profiler deinitialization | Success |

The [driver permission check](https://developer.nvidia.com/ERR_NVGPUCTRPERM) stopped this route before metric selection. Neither a positive capability flag nor a buffer size proves access. Even a successful image read would leave the simultaneous instruction and DRAM counters, device scope across independent D3D11 clients, 100 ms timestamps, accuracy, overhead and power to be measured. Keep execution and bandwidth disabled. The device busy chart and WDDM contributors continue independently.

**Reproduction.** The standalone MSVC target is excluded from ordinary builds and installation. This test used the Windows x64 `cuda_cupti` 13.4.58 and `cuda_cudart` 13.4.49 development files from [NVIDIA's CUDA 13.4.1 manifest](https://developer.download.nvidia.com/compute/cuda/redist/redistrib_13.4.1.json). Both archives matched the listed SHA-256 digests. No toolkit was installed. From a developer shell, make the two SDK include directories available through `INCLUDE`, their x64 import libraries through `LIB` and the matching CUPTI DLL directory through `PATH` for this diagnostic. Use the existing [MSVC headless preset](../BUILDING.md#headless-builds-and-checks).

```powershell
cmake --build --preset windows-msvc-headless-release --target procglass_windows_pm_support
.\build\windows-msvc-headless\Release\procglass_windows_pm_support.exe
```

Without arguments, exit 0 requires an availability image for every enumerated CUDA device. Exit 1 indicates an unavailable device or failed counter query, including the observed permission denial. Exit 2 indicates setup or cleanup failure. No SDK files ship with ProcGlass. The [toolkit license](https://docs.nvidia.com/cuda/eula/index.html) lists CUPTI among its components. Redistribution of the exact versioned binaries and any companion libraries would require separate review.

### Elevated NVIDIA counter configuration

2026-12-16, 0.16.80, Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64, CUPTI 13.4.58. Use the [standalone target and SDK paths](#permission-to-read-nvidia-performance-counters) above. Add `--metrics` to build a host configuration from the actual availability image and check both collection scopes and the pass count. The configuration check never reserves the device or starts sampling. It returns 1 for an unsupported or multi-pass configuration and 2 for invalid arguments.

The ordinary MSVC headless Release probe reproduced error 35. The elevated probe read all 9,232 bytes in both Debug and Release. On GA102, CUPTI reported device scope for `sm__thread_inst_executed_pred_on_realtime.sum` and `dram__bytes.sum`, the same two metrics used in the [Linux reference](nvidia-context-counters.md#instruction-isolation). Both builds generated a 1,896-byte configuration in one pass. Neither driver permissions nor the ordinary desktop changed. Actual inclusion of unrelated graphics applications, sample boundaries and magnitude still require controlled measurements.

### Timed NVIDIA counters across D3D11 workers

Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, 0.16.82. The standalone MSVC probe now has one explicit live mode. `--sample 0` reserves the first CUDA device for a six-second measurement with the [CUPTI PM sampling API](https://docs.nvidia.com/cupti/main/main.html#cupti-pm-sampling-api). The default and `--metrics` paths leave sampling off. Ordinary access failed with error 35. Only the diagnostic ran as administrator. The desktop has no CUDA or CUPTI imports. No driver setting changed.

The [probe](../../tools/windowsPmSupport.cpp) uses the single-pass device configuration, a 100,000,000 ns GPU-time trigger, 4 MiB of hardware buffering and at most 128 decoded samples in 32 MiB. It stops before decoding, rejects overflow and incomplete decoding, then releases the counters. Each session returned 60 complete records. The first start timestamp was later than its end. Drop this record and use only its end as the baseline. Subsequent samples must have contiguous, strictly increasing endpoints. The [worker controller](../../tools/windowsPmWorkers.py) checks adapter LUID, physical node mask and three CUPTI timestamps bracketed by QPC. Both workers must start and finish inside their scheduled interval. An overlap requires intersecting worker command windows.

[Raw PM and worker logs](windows-nvidia-pm-0.16.82.zip) include MSVC headless Release and Debug samplers, both with Release workers. For each sampler, 59 usable intervals spanned 99,997,722–99,997,726 ns across the two runs. Each trial issued eight repetitions of the following five conditions. Both workers were ordinary D3D11 processes independent of the sampler. Each compute action dispatched the existing shader 60 times across 2,048 × 2,048 threads. Each copy action issued 120 copies of a 16 MiB texture.

| Worker A | Worker B | Thread instructions per interval, both runs | Median DRAM bytes, Release | Median DRAM bytes, Debug |
| --- | --- | ---: | ---: | ---: |
| Idle | Idle | 0 | 797,358,848 | 797,373,120 |
| Compute | Idle | 45,046,824,960 | 1,810,056,768 | 1,810,054,976 |
| Idle | Copy | 0 | 2,818,724,480 | 2,818,691,648 |
| Compute | Copy | 45,046,824,960 | 4,130,029,248 | 4,129,905,600 |
| Idle | Compute | 45,046,824,960 | 1,810,012,096 | 1,809,703,040 |

All 80 controlled windows met the timing check. Compute produced 179 measured instructions per thread in either job, including concurrent copies. This ratio comes from the hardware reading itself. An independent instruction reference is still required. The copy payload was 2,013,265,920 bytes, while the median increase over idle was about 2.02 GB. Payload alone cannot predict off-chip reads and writes because of caching, compression and background traffic. The counts apply to the adapter. They provide no per-process engine ranking.

The two earlier controls used 180 dispatches and 350 copies. Their first overlapping commands crossed the next sample boundary by about 2.7 and 32.5 ms. The verifier rejects both as ambiguous. The [replay tests](../../tests/WindowsPmWorkersTest.py) also reject missing commands, shifted timing, clock or adapter mismatches, overflow and failure to release the device.

**Reproduction.** Use the [standalone SDK setup](#permission-to-read-nvidia-performance-counters) with the matching CUDA CRT 13.4.59 include directory for `cupti_activity.h`. Build both `procglass_windows_pm_support` and `procglass_windows_gpu_probe`. From the repository root, start the worker controller as an ordinary user with fresh output paths. At `ready`, run the second command from an elevated Command Prompt with the verified SDK DLLs on its path. Run replay after both commands finish.

```text
python tools/windowsPmWorkers.py build\pm.log build\workers.json
build\windows-msvc-headless\Release\procglass_windows_pm_support.exe --sample 0 > build\pm.log
python tools/windowsPmWorkers.py build\pm.log build\workers.json --replay
python tests/WindowsPmWorkersTest.py
```

Use `--full` for the larger workloads or to replay the archived overrun controls. Continuous decoding, missing triggers, clock changes, wrap, contention, validated peaks, magnitude error, R-005 costs, power and redistribution review remain open. No execution or bandwidth series has been enabled in the desktop.

### Continuous NVIDIA PM decoding

0.17.1, Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, CUPTI 13.4.58. The [MSVC diagnostic](../../tools/windowsPmSupport.cpp) can [decode while sampling](https://docs.nvidia.com/cupti/main/main.html#cupti-pm-sampling-api). Run `--stream 0 305` with the setup above for a five-minute control, then `python tools/windowsPmWorkers.py build/pm.log --replay`. Durations from 6 to 320 seconds are supported. The hardware buffer stays at 4 MiB. One 463,996-byte image holds up to 128 records. Reinitialize it after 96 complete records with no partial record pending. The first end timestamp supplies a baseline once per session. A reset carries that baseline forward.

In the first pilot, polling on the trigger boundary produced a successful decode with stop reason OTHER. The diagnostic rejected it. Polling 15 ms behind each trigger avoided that ambiguity. Another pilot exposed an 810 ns overlap between separately decoded batches. The diagnostic stores both timestamps. It rejects discontinuities over 10 µs, durations outside 99–101 ms, missing records, incomplete decoding and overflow. Replay checks these bounds, both device scopes, the pass count, each clock bracket, delivery order, image resets and cleanup. The limits are diagnostic tolerances. The readings still need a history clock mapping that preserves missing coverage.

[Raw PM, worker and power logs](windows-nvidia-stream-0.17.1.zip) include those failed pilots. Release delivered 3,050 records in 305 seconds with 31 resets. After dropping the first, the 3,049 intervals lasted 99,997,718–99,997,784 ns. Records 41 through 3,040 spanned 299.993199 seconds after warm-up. Across the whole run, 34 positive and 42 negative boundary differences ranged from −1,517 to +223 ns. Delivery after each measured end took 26.10/34.24/35.36 ms at p50/p95/p99, maximum 43.04 ms. This measures evaluation in the diagnostic, excluding desktop publication. Replay rejects a missing trigger, shifted timestamps, a lost reset and a delivery before the sample ends.

At record 777 a second elevated Debug probe attempted to reserve the adapter. Its counter availability query returned 999 (`CUPTI_ERROR_UNKNOWN`). The active session kept recording. The same Debug setup succeeded after Release stopped. A 12-second stream and a six-second stop-then-decode Release control each matched all 40 independent D3D11 worker windows. Ordinary Debug and Release access remained denied. The 305-second run preceded the final exit-status checks for baseline age, record count and final trigger. Replay verified all three on the saved log.

Sampler process CPU including log writes was 2,062.5 ms over 305 seconds (6.76 ms/s). The ordinary NVML observer logged QPC nanoseconds, board power, clocks and utilization once a second with the display active. Median board power was 39.15 W in the preceding 30 seconds, 45.06 W during seconds 10–40 and 40.37 W during seconds 310–340. The before window included unrelated activity up to 118 W. Median SM and memory clocks were 210 and 405 MHz throughout these windows. This single desktop trial cannot isolate the profiler's incremental power or predict the integrated recorder cost.

The [CUDA 13.4.1 component list](https://docs.nvidia.com/cuda/archive/13.4.1/eula/index.html) names `cupti.dll`. The test archive supplies a versioned CUPTI DLL and companion libraries. ProcGlass distributes none of them. The diagnostic uses a local SDK outside the normal offline build and package. Review the exact files and applicable terms before considering bundled delivery.

### Independent NVIDIA counter calibration

0.17.2, Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64. The [ordinary CUDA worker](../../tools/windowsPmCalibration.py) uses two straight-line SM 8.6 kernels. NVIDIA's `ptxas` 13.4.59 assembled the code. `nvdisasm` 13.4.49 provided independent instruction counts through EXIT, including address calculations and stores. The disassembly and binary SHA-256 are in the [raw logs](windows-nvidia-calibration-0.17.2.zip). The two trials produced identical binaries. No instruction count comes from the profiler under test.

Each launch uses 8,388,608 threads. Arithmetic executes 267 instructions per thread including 256 fused multiply-adds and stores one float. Streaming executes 11 instructions per thread, reading and writing 16 bytes each. A seeded pseudorandom 128 MiB source and separate destination exceed the 6 MiB L2 cache. The worker verifies every copied byte after warm-up. Ten cycles alternate idle, twelve arithmetic launches, sixteen streaming launches and both in sequence. The [separate D3D11 trials](#timed-nvidia-counters-across-d3d11-workers) cover overlapping clients.

The probe and worker matched full LUID, physical node and PCI address. NVML reported 10,240 cores, maximum SM clock 2,100 MHz, memory clock 9,501 MHz and 384 memory bus bits. CUDA independently reported 80 SMs, 9,501,000 kHz memory and the same bus width. These yield the [Linux reference](../../src/collect/linux/NvidiaRecords.hpp) rates of 21,504,000,000,000 thread instructions/s and 912,096,000,000 bytes/s (two transfers per clock). These are fixed normalization references. The worker polled 1,800 and 9,251 MHz during both tests. Each ratio uses the actual interval duration. No other board has been qualified.

| Action | Expected thread instructions | Requested bytes | Median instruction error, Release / Debug | Median byte error, Release / Debug |
| --- | ---: | ---: | ---: | ---: |
| Arithmetic | 26,877,100,032 | 402,653,184 | −0.030% / −0.018% | +2.161% / +2.229% |
| Streaming | 1,476,395,008 | 4,294,967,296 | −0.126% / −0.319% | +0.212% / +0.221% |
| Combined | 28,353,495,040 | 4,697,620,480 | −0.026% / −0.019% | +0.200% / +0.210% |

All 80 submit-to-synchronize windows fit inside the scheduled PM samples. Starts were 10.09–10.64 ms after the scheduled boundary and all completed by 18.05 ms. The longest command took 7.88 ms. Replay subtracts each run’s idle median from raw counts **only for calibration**. Background work varied. The largest single deviations were +5.82% on streaming instructions and +10.21% on arithmetic traffic. Requested bytes exclude incidental traffic and cache effects. These errors include differences between requested transfers and physical DRAM traffic.

In Release, median raw execution / DRAM percentages were 0.001 / 1.295 at idle, 1.251 / 1.746 during arithmetic, 0.070 / 6.014 during streaming and 1.319 / 6.455 for both. Ordinary busy polls returned the same four distinct values for arithmetic and streaming in each trial. The [wider busy windows](#timestamped-device-busy-windows) cannot substitute for either counter. Do not assign device counts to individual workers.

**Reproduction.** Use the [standalone setup](#permission-to-read-nvidia-performance-counters) and place the matching `ptxas` and `nvdisasm` tools on the ordinary worker’s path. The trials used the SHA-256 checked `cuda_nvcc` and `cuda_nvdisasm` archives from the same manifest. Run `python tools/windowsPmCalibration.py build/cal.log build/cal.json` with fresh paths. After `ready`, run the separate sampler with `--stream 0 6` into `build/cal.log`. Repeat the Python command with `--replay` to verify timing, disassembly, references and magnitude without device access.

### NVIDIA PM history on the Windows capture clock

0.17.3 on Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, CUPTI 13.4.58. Use the same [MSVC headless Release diagnostic and timed D3D11 workers](#timed-nvidia-counters-across-d3d11-workers) with `--history 0 305`. This mode checks the calibrated model, physical node, SM count, memory width and memory clock and requires a unique CUDA LUID in the recorder's WDDM adapter list. It sends counts to the [Windows converter](../../src/collect/windows/NvidiaPm.hpp), then to the 3,001-slot hardware history with a five-minute cutoff. Every row must be readable from a separate tray publication on that slot. No CUPTI dependency enters the ordinary build.

Compute rates from the raw nanosecond duration using the [calibrated peaks](#independent-nvidia-counter-calibration). Map both endpoints independently to the millisecond capture clock using the session's initial offset. A clock rollback, sleep or divergence above 2 ms invalidates the session. Reject repeated, invalid, future or overlapping history rows. A discontinuity in a diagnostic run fails qualification. In replay, two valid records separated by a missing trigger retain their own windows and leave the intervening time uncovered.

[Raw PM, history and worker logs](windows-nvidia-history-0.17.3.zip) contain the 305-second run and a 12-second calibration control. All 3,049 and 119 usable intervals mapped and published. Replay recomputed every endpoint and normalized value, checked 40/40 scheduled D3D11 commands and verified the calibration commands. In the long run the raw durations were 99,997,691–99,997,747 ns. At 31 image resets and throughout the run the time conversion preserved adjacent 99 or 100 ms windows. Thirty-four gaps and 42 overlaps of −243 to +1,179 ns remained in the raw log, below the history clock resolution. At p50/p95/p99 the evaluation delays were 21.94/30.93/36.74 ms. Maximum was 52.53 ms. Diagnostic CPU with publication and logging was 6.66 ms/s, compared with 6.76 ms/s for the earlier stream alone. The runs used different desktop workloads.

The [headless regression](../../tests/WindowsCountersTest.cpp) exercises 3,100 records with alternating instruction counts, a retained reader, buffer wrap and independent adapter lookups. Warm conversion and publication allocated zero ordinary C++ buffers. Synthetic faults cover sleep, profiler and capture clock disagreement, duplicate and missing windows, invalid counts and late batches. This qualification covers device-wide counters with working profiling permissions. It supplies no new process evidence. Driver denial, a missing SDK or a competing profiler must leave ordinary capture usable.

The 0.17.4 [Windows tray test](../../tests/WindowsTrayTest.cpp) supplies a synthetic 75% execution and 50% bandwidth interval on top of 25% busy and a separately recorded WDDM client. Switching off profiling returns the tray to busy. The engine ranking keeps its own one-second observation. The [timeline test](../../tests/HardwareTimelineInteractionTest.cpp) verifies the engine label and rejects a separate DRAM ranking in that Windows history.

### Optional Windows NVIDIA recorder

0.17.5, Windows 11 x64 build 26200, RTX 3080 Ti, driver 616.64. The standard desktop and installer omit the [optional collector](../../src/collect/windows/NvidiaSession.cpp). For a local MSVC build, use the [headless developer shell](../BUILDING.md#headless-builds-and-checks) with the matching CUDA Runtime, CRT and CUPTI headers on `INCLUDE` as in the [qualification setup](#permission-to-read-nvidia-performance-counters). Set `$dll` to the absolute path of the trusted local `cupti64_2026.3.0.dll`. Keep its SDK companions in that directory. Use a separate build directory.

```powershell
cmake --preset windows-msvc-headless -B build/windows-msvc-pm -DPROCGLASS_BUILD_APP=ON -DPROCGLASS_BUILD_UI=ON "-DPROCGLASS_WINDOWS_CUPTI_DLL=$dll"
cmake --build build/windows-msvc-pm --config Release
cmake --build build/windows-msvc-pm --config Release --target procglass_windows_scrub_probe procglass_windows_sleep_probe
ctest --test-dir build/windows-msvc-pm -C Release --output-on-failure
```

This build loads the CUDA driver from System32 and CUPTI from the configured path only on request. The session requires one tracked GPU, a unique physical LUID, the calibrated profile, device scope and one pass. A dedicated thread drains a 4 MiB hardware buffer into one reusable image of at most 128 samples. Availability, configuration and decoded buffers each have a 16 MiB ceiling. Clock discontinuity, overflow or invalid rows stop the session. A generation change prevents late publication after disabling or changing the selected charts. The ordinary busy series continues during profiling. No SDK files are bundled or downloaded during configure or build.

Run the [recorder test](../../tests/WindowsRecorderTest.cpp) with `--require-nvidia-fallback` for denied or contended access. Both tests recorded 41 ordinary scans in four seconds, with no PM rows. With access, `--require-nvidia` saw 37 and 39 updates either side of a toggle. `--nvidia-five-minutes` saw 3,097 updates over 310 seconds with 3,000 retained, no skipped client reads and an unchanged one-interval tray copy. A second profiler failed to acquire the device without disturbing this run. After release the recorder returned to busy and a new session added 39 readings. The test used the fast process setting.

Use `procglass_windows_scrub_probe.exe smoke-fast --nvidia` for the private Vulkan reopen control or `reopen-fast --nvidia` for five minutes. The probe checks that the original pin has execution and bandwidth. The 753 ms pin in the short test correctly lacked busy time during its [startup gap](#timestamped-device-busy-windows). The 310.4-second control retained 300,000 ms of CPU coverage. At the restored 22.106 s pin, slot zero showed 0.157% execution, 1.970% DRAM bandwidth and 35% busy, each from its own source. Hardware and process history were both available. Both tests use simulated shell notifications and leave saved preferences untouched. The [cost script](../../tools/windowsCosts.py) also accepts `--nvidia` and requires an active session at every measurement.

### GPU inspector windows

In 0.17.6 a GPU pin reported the ordinary hardware interval even when busy and profiled counters came from different windows. A range summary could miss a delayed counter publication at the same hardware deadline. The [0.17.7 inspector replay](../../tests/HardwareTimelineInteractionTest.cpp) places a 100 ms execution and bandwidth interval inside a 200 ms busy observation and a one-second hardware sample. The 950 ms pin displays 75% execution and 50% bandwidth over 900–1,000 ms and 25% busy over 810–1,010 ms. The range shows 100 ms and 200 ms observed separately. A gap, different adapter and switch back to busy preserve the expected values or absence. An incoming busy interval also invalidates a frozen view while profiling is active.

### Resuming Windows NVIDIA counters

0.17.6, local MSVC Release with CUPTI 13.4.58, Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64. Run the [observer](../../tools/windowsSleepProbe.cpp) with `--observe-nvidia` and profiling access. Use the same [external sleep and timer](#sleep-and-automatic-resume) after the observer prints `ready`. Only the 100 ms process recorder requests the device counters. The 500 ms process recorder is the ordinary control. Both use a 100 ms hardware deadline. The probe holds independent readers across sleep.

In 0.17.5 the two NVIDIA counters were missing ten seconds after wake. Subscription to [suspend and resume notifications](https://learn.microsoft.com/en-us/windows/win32/api/powerbase/nf-powerbase-powerregistersuspendresumenotification) alone did not resolve it. A diagnostic build recorded successful driver startup three seconds after the resume notification, then a rejected interval 622 ms into the new session. Manually restarting later in the same process worked. The exact cause of the rejection remains unknown.

The recorder invalidates the session at suspend and gives its thread up to 500 ms to release the driver. On resume it waits one second before starting with a new clock reference. If that session starts and ends within 15 seconds, it makes one more attempt at the end of those 15 seconds. A change of selection, disable or shutdown cancels pending work. Denied and unavailable startups get no timed retry. No rejected interval is stretched or filled in.

The final timed S3 trial ran from 13:08:48.672 to 13:09:59.216 UTC on 2026-12-16. Windows reported target and effective state 4 with zero hibernation reads and writes. The observer saw 67,489 ms suspended. After trimming the uncertain edges, both 65,596 ms gaps contained zero CPU coverage and no measured source. Both original pins survived. In the 100 ms recorder, profiling was inactive at ten seconds. By 26 seconds the single retry had succeeded, both counters had fresh samples within the previous second and the pre-sleep intervals were still readable. All 14 sources resumed on this recorder and all 12 on the control. The original power plan was restored and no wake timer remained.

The opt-in recorder test also selected an absent adapter first. It made zero attempts until the tracked GPU was restored. With access the two four-second periods delivered 37 and 39 updates. Without access 47 ordinary scans completed with no PM rows. The Vulkan smoke test recovered its 805 ms pin and both PM values. Busy was still in its startup gap.

### Windows NVIDIA recording costs

Windows 11 Pro x64 build 26200, Core i7-5820K, RTX 3080 Ti, NVIDIA 616.64, local MSVC Release with CUPTI 13.4.58. These are short, paired observations on one machine. Both sides of each pair used the same executable with profiling access. The only setting changed within a pair was NVIDIA profiling. The standard installer does not include CUPTI. Keep profiling off by default. In both passes a never-opened tray with profiling required about 130 MiB more private memory. The power difference depended strongly on the desktop baseline.

[Raw observations](windows-nvidia-costs-0.17.6.zip) include both passes. Pair values below are **off / on**. The first pass, 0.17.5, used eight seconds of warm-up and eight seconds of idle measurement for the five active modes at both process cadences. Before opening the timeline at 500 ms, private memory was 44.63 / 174.14 MiB, CPU time 21.22 / 40.82 ms/s and board power 39.44 / 45.59 W. At 100 ms these were 78.91 / 209.34 MiB, 57.87 / 60.19 ms/s and 38.93 / 45.28 W. Visible and scrubbing trials submitted about 120 frames/s.

The second pass used the 0.17.6 recorder (`e66288e`), a 100 ms hardware deadline and five-minute retention. The [R-005 driver](../../tools/windowsCosts.py) ran the absent control once. It then ran each of the ten pairs once, with profiling first at 500 ms and last at 100 ms. The desktop probe and its control process ran elevated. The workload and NVML observer ran with ordinary privileges. Its shell notifications were simulated. Each probe warmed up for 12 seconds, after three visible seconds for the hidden mode. An eight-second idle window preceded a clean eight-way Windows Clang headless Release build of `procglass_windows` and `procglass_presentation`. The mixed window followed a two-second warm-up with 40 active bursts interleaved with 40 idle slots over eight seconds. The mixed job ran CPU and disk work, dedicated GPU allocations and loopback TCP transfers. The cost probes required active counters at each query when profiling was enabled.

The separate NVML observer logged device power, clocks and utilization once a second. Board watts are medians for the samples inside the workload's performance-counter timestamps. They include other GPU clients. With ProcGlass absent the second pass measured 14.95 W idle and a 12.443-second build. The visible and scrubbing trials in this pass submitted 12.7–12.9 frames/s. In idle visible and scrubbing trials ProcGlass’s busiest WDDM engine rose from roughly 1% with profiling off to 48–50% with profiling on. This is a material cost on this setup. The difference in frame rate between passes limits comparison across them. The 500 ms never-opened tray added 24.05 W in the second pass and 6.15 W in the first.

**Idle trials** · RSS is working set. Timer wakes count recorder timer expirations, excluding the profiler's ten drain deadlines per second. Total scheduler wakeups were unavailable. GPU % is the process's busiest WDDM engine over observed time. A dash means no engine observation. This is separate from the device-wide execution counter.

| Mode | Process ms | CPU ms/s | RSS MiB | Private MiB | Timer wakes/s | Frames/s | GPU % | Board W |
| --- | ---: | --- | --- | --- | --- | --- | --- | --- |
| Sampler | 100 | 52.6 / 52.6 | 58.2 / 185.4 | 76.7 / 207.6 | 12.3 / 12.1 | 0.0 / 0.0 | — / — | 15.0 / 38.9 |
| Sampler | 500 | 21.5 / 33.1 | 45.0 / 172.5 | 42.5 / 173.7 | 10.9 / 10.7 | 0.0 / 0.0 | — / — | 15.1 / 39.1 |
| Tray before open | 500 | 1.9 / 36.9 | 50.2 / 176.7 | 44.5 / 174.9 | 13.8 / 12.3 | 0.0 / 0.0 | — / — | 15.4 / 39.5 |
| Tray before open | 100 | 63.7 / 60.2 | 63.7 / 189.8 | 78.9 / 209.1 | 13.8 / 12.6 | 0.0 / 0.0 | — / — | 15.3 / 40.0 |
| Hidden | 100 | 61.7 / 61.7 | 135.3 / 256.9 | 166.2 / 294.3 | 13.8 / 13.0 | 0.0 / 0.0 | — / — | 15.3 / 40.8 |
| Hidden | 500 | 0.0 / 46.7 | 105.6 / 228.6 | 93.6 / 223.9 | 12.7 / 12.6 | 0.0 / 0.0 | — / — | 15.7 / 41.3 |
| Visible | 500 | 21.1 / 32.6 | 180.4 / 302.0 | 203.6 / 332.5 | 13.6 / 12.9 | 12.9 / 12.9 | 1.1 / 49.4 | 30.8 / 41.6 |
| Visible | 100 | 49.9 / 57.5 | 207.0 / 328.4 | 272.2 / 400.5 | 12.9 / 12.3 | 12.9 / 12.9 | 1.1 / 48.3 | 30.7 / 42.2 |
| Scrub | 100 | 95.8 / 90.1 | 206.8 / 328.7 | 272.3 / 400.4 | 12.0 / 14.0 | 12.9 / 12.9 | 1.1 / 49.5 | 31.3 / 41.7 |
| Scrub | 500 | 75.4 / 27.1 | 181.4 / 302.6 | 204.6 / 332.3 | 12.0 / 13.1 | 12.9 / 12.9 | 1.1 / 49.5 | 31.1 / 42.6 |

**Parallel build and mixed trials**

| Mode | Process ms | Build s | Build CPU ms/s | Build W | Mixed CPU ms/s | Mixed W |
| --- | ---: | --- | --- | --- | --- | --- |
| Sampler | 100 | 11.81 / 12.38 | 63.5 / 68.1 | 14.8 / 39.2 | 44.9 / 60.4 | 28.2 / 39.4 |
| Sampler | 500 | 12.70 / 12.23 | 23.4 / 26.8 | 17.0 / 39.2 | 25.3 / 27.3 | 28.8 / 39.5 |
| Tray before open | 500 | 11.91 / 12.33 | 18.2 / 36.7 | 15.3 / 39.5 | 1.9 / 33.0 | 29.0 / 40.1 |
| Tray before open | 100 | 13.36 / 11.91 | 61.8 / 64.1 | 16.4 / 40.0 | 75.2 / 52.5 | 29.2 / 40.5 |
| Hidden | 100 | 13.28 / 12.93 | 54.0 / 51.7 | 15.2 / 40.7 | 59.8 / 67.5 | 29.9 / 41.3 |
| Hidden | 500 | 15.07 / 11.93 | 13.5 / 24.7 | 15.7 / 41.3 | 0.0 / 25.3 | 30.7 / 41.8 |
| Visible | 500 | 12.55 / 12.83 | 34.6 / 37.3 | 31.3 / 41.4 | 29.3 / 23.2 | 31.6 / 42.0 |
| Visible | 100 | 12.01 / 12.63 | 73.7 / 96.9 | 31.5 / 42.1 | 69.6 / 63.2 | 31.9 / 44.0 |
| Scrub | 100 | 12.68 / 11.96 | 77.9 / 75.1 | 31.6 / 41.7 | 76.6 / 78.0 | 31.4 / 42.5 |
| Scrub | 500 | 12.44 / 12.05 | 74.9 / 26.9 | 31.6 / 42.3 | 85.8 / 32.9 | 31.7 / 43.6 |

The [probe](../../tools/windowsCosts.hpp) measures CPU time with `GetProcessTimes`. Its coarse increments include zeros in short samples with confirmed recorder activity. Single build times and CPU changes in either direction are descriptive. Local development overlapped parts of this pass, including the hidden 500 ms build without profiling. The benchmark executable and the two library targets' sources stayed fixed. The recorder counted 0 WDDM request overruns across the measured windows. The [core default decision](#cost-with-independent-wddm-polling) also uses longer attribution and retention trials.

In the archive, `costs.csv` includes per-window durations, recorder timer wakes, scans, path and GPU requests, memory and frames. `times.csv` maps trial index, profiling flag, mode, period and workload to start and end in performance-counter nanoseconds. Join those bounds to `power.csv`. The earlier `idle.txt` stores frequency, then mode, period, profiling flag, two performance-counter ticks and the probe's before and after rows, plus the sampler publication row. Use that frequency to match `idle-power.csv`.

### Timestamped device busy windows

The previous Windows collector called `nvmlDeviceGetUtilizationRates` every hardware deadline and stored the reading on the hardware interval. On this system two or three 100 ms calls could refer to one driver sample. Windows now drains [buffered utilization samples](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlDeviceQueries.html) on the hardware clock. Only consecutive usable driver timestamps bound a busy interval. A 500 ms poll can deliver several separate observations. The driver reports a percentage of time busy, with no instruction counts.

On 616.64 an initial eight-second comparison returned only 14 valid intervals. In a trace of the API results, NVML timestamps advanced by about 244 ms per 200 ms of capture time and sometimes ran ahead of the query. A clock correction occurred at about five seconds. Exclude the first six seconds of capture, including intervals crossing that boundary. The reader anchors UTC microseconds to elapsed boot time. It discards the baseline across suspend, a UTC shift over 4 ms, a poll gap over 12 seconds, query failure, overflow or a tracking change. It rejects duplicate or future timestamps, invalid percentages, intervals outside 100–1,200 ms and abrupt spacing changes. A shared buffer holds 128 raw samples, with room for 128 converted intervals per adapter. The live label expires one observed period after the last interval. Where the driver lacks buffered utilization, a separate gauge updates at most once per second.

Build `procglass_windows_gpu_probe` with Windows Clang headless Release. On the single-board RTX 3080 Ti system run `python -B tools/windowsNvidia.py fast.csv --busy 100` and repeat with a fresh filename and `--busy 500`. A separate process alternates idle, compute, copy and idle in two-second phases. The recorder publishes after 16 seconds and a second NVML client reads every 100 ms. The two clients can receive slightly different timestamp corrections. The first comparison used delivery of the ready message as the capture origin and saw up to 10.317 ms of endpoint error. The final probe brackets the recorder's own elapsed clock between two UTC readings before sending that origin to the parent. Check unique endpoint matches and exact percentages, with up to 10 ms endpoint and 4 ms duration differences across clients. These are probe tolerances. The driver offers no such guarantee here.

Windows Clang headless Release 0.16.39, build 26200, RTX 3080 Ti driver 616.64, 2026-12-16. [Recorded windows and independent client timestamps](windows-busy-windows-0.16.39.csv) show exact percentages in both trials. The 100 ms run overlapped part of a build. The 500 ms run occurred separately.

| Hardware poll | Recorded windows | Min / median / max width | Covered time | Max endpoint offset | Median / max absolute width difference | Above 4 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 49 | 199 / 200 / 200 ms | 9,796 ms | 7.910 ms | 0.152 / 6.652 ms | 1 |
| 500 ms | 46 | 189 / 200 / 201 ms | 9,194 ms | 6.943 ms | 0.131 / 11.197 ms | 3 |

Both comparison commands returned failure on the duration limit. The largest disagreement paired a 189 ms recorder interval with 200.197 ms on the independent client. The recorder preserves its own driver timestamps and a 1 ms gap in the 100 ms trial. Neither run supports a 10 Hz device busy claim. The internal timing checks cover backlog, short or repeated stamps, gaps, future data, out-of-range values, UTC adjustment and suspend. Native reset, multi-board and unsupported-driver behavior remain unverified.

### GPU busy publication time

The [earlier five-minute audit](#gpu-coverage-across-3000-scheduled-intervals) found two windows ending 1 ms ahead of the reader. Driver timestamps arrived before the UTC query ended, but the fixed conversion to the recorder clock can differ slightly from its current millisecond reading. In 0.16.69 the sampler checks both clocks again at query completion. If a valid end is still ahead, one pending interval waits for the next hardware poll, retaining its original boundaries and percentage. A poll can now publish that interval and all 128 new ones. A clock discontinuity, failed query, suspend or source reset discards the pending reading. The 4 ms clock tolerance and minimum 100 ms interval width bound the pending count to one.

The [clock test](../../tests/WindowsCountersTest.cpp) reproduces the 1 ms lead, including a batch containing another completed interval. It checks release on an empty poll, a repeated timestamp, release alongside a new interval, suspend and a UTC jump during collection. The [live reader](../../tools/windowsGpuProbe.cpp) now checks the latest end against the capture clock on each publication during the 16-second comparison.

Windows 11 Pro x64 build 26200, RTX 3080 Ti driver 616.64, Clang headless Release, 2026-12-16. The [new measurements](windows-busy-windows-0.16.69.csv) used the same [independent NVML comparison](#timestamped-device-busy-windows). No publication contained a future window.

| Hardware poll | Matching percentages | Min / median / max width | Covered time | Max endpoint offset | Median / max absolute width difference |
| --- | ---: | ---: | ---: | ---: | ---: |
| 100 ms | 49/49 | 199 / 200 / 200 ms | 9,795 ms | 1.503 ms | 0.081 / 0.946 ms |
| 500 ms | 50/50 | 199 / 200 / 201 ms | 9,996 ms | 5.384 ms | 0.083 / 3.816 ms |

Both trials passed the endpoint and duration tolerances. The earlier duration failures remain relevant. Waiting for the recorder clock does not correct differences between NVML clients. The device still delivers about five observations per second.

After the change, Clang headless Release counted zero ordinary C++ allocations in 185 and 35 stable sampling and publication intervals at 100 and 500 ms. Other intervals allocated 7,790 and 1,777 times. Both [short desktop controls](#following-an-exited-worker-through-tray-reopen) in Clang Release passed all 18 comparisons per cadence at the restored pin and its two neighbors. Each used a private Vulkan desktop with simulated shell callbacks and 32 ms pulses.

## Windows diagnostics

**Queues and memory · 2026-12-15** Windows Clang Release 0.16.7 samples disk and RAM at each hardware deadline. The ready-thread gauge has a separate 601-interval history. It runs on the first hardware deadline at least 500 ms after its last scheduled poll. Pin a point for the sampled value or select a range for its peak, including an observed end value. A reading requires two valid endpoints. Late samples, suspend, a disabled source or disk rebinding leave a gap. Each diagnostic has its own coverage. None supplies the duration needed for Linux-style stall percentages.

| Reading | Meaning and limit |
| --- | --- |
| [System processor queue length](https://learn.microsoft.com/biztalk/technical-guides/using-the-performance-analysis-of-logs-pal-tool) | Runnable threads waiting to execute across the machine, excluding threads currently executing. A snapshot cannot show how long any one thread waited. |
| [Low memory notification](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-creatememoryresourcenotification) | A nonblocking query of Windows' low physical memory notification. No signal does not imply high available memory. Page reads and fault counts also include ordinary file-backed page-ins. |
| [Physical disk current queue length](https://learn.microsoft.com/en-us/sharepoint/administration/storage-and-sql-server-capacity-planning-and-configuration) | Requests outstanding on the selected physical disk, including in-service operations. Concurrency, device parallelism and higher-level serialization make this an unreliable estimate of application wait time. |

The sampler probe used the default 100 ms hardware and 500 ms process periods. Each workload lasted about 3.2 s. Idle and one spinning thread pinned to one logical CPU both measured zero ready threads. An initial poll at 100 ms with eight threads pinned to that same CPU produced a time-weighted mean of 6.77 and peak of 7. After limiting the ready-thread poll to 500 ms, sixteen threads on that CPU produced a mean of 12.45 and peak of 15, with zero again at idle and with one worker. A 64 MiB page-touch trial left low memory clear. Synthetic positive, negative and unavailable samples passed. A real system-wide low-memory condition still needs an isolated test machine.

One synchronous uncached reader using random 128 KiB reads on a 2 MiB file measured mean depth 0.87 and 0.84, peaks 1 and 2. Sixteen readers on separate files on the same system disk measured 15.01 and 14.85, peaks 17 and 16. The same number of readers sharing a single file peaked at just 1 in two trials. A queue of one cannot rule out waits above the disk. In the final repeat the single and sixteen-file means were 0.94 and 14.99, peaks 1 and 18. The diagnostic uses the same PDH batch and validated device binding as transfer bytes and adds no device opens, volume reads or timer wakes.

Two warmed Windows Clang Release trials of 100 counter batches each compared the CPU and disk PDH queries with all three diagnostics added at every poll. Baseline medians were 218 and 273 µs, p95 387 and 449 µs. With diagnostics the medians rose to 2,045 and 2,066 µs, p95 2,591 and 2,544 µs. Isolating the new queries gave a median of 1,943 µs with the processor queue alone versus 280 µs with the disk and memory diagnostics alone. Keeping processor queue reads to two per second at the default hardware cadence cuts their frequency by 80% and can miss shorter queues. The recorder timer remained shared. In the final six trials it woke 31–35 times over 3.1–3.5 s.

**Temperature · 2026-12-15** The Windows Clang Release 0.16.6 recorder reads the NVML GPU sensor on the same handle as the selected adapter's busy counter. No new timer is armed. The measured timestamp, source selection and awake-clock checks use the hardware sample. Poll at the first hardware deadline at least one second after the last scheduled poll. Only successful readings on the display's 0–120 °C scale are used.

On RTX 3080 Ti / 616.64, the Direct3D probe captured 61 °C at 10.006 s. The separate `nvidia-smi --query-gpu=temperature.gpu --format=csv` command showed 62 °C during the workload and 61 °C at the end. A second check bracketed a direct read with two 61 °C results. Both clients use the same physical sensor. The warmed median and p95 of 100 back-to-back calls were 0.1 and 0.2 microseconds, measuring the cached driver query. The native counter fixture reported zero first-party allocations after warm-up.

- CPU temperature remains unavailable. This host returned no Win32_TemperatureProbe rows. [Microsoft documents the missing live reading](https://learn.microsoft.com/en-us/windows/win32/cimwin32prov/win32-temperatureprobe). An ACPI thermal zone alone cannot establish the CPU package identity.
- Disk temperature remains unavailable. The [storage temperature descriptor](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ns-winioctl-storage_temperature_data_descriptor) can describe several sensors. No standby-safe, per-disk mapping was verified. The temperature path made zero storage queries. Physical spin-ups were not instrumented.
- Synthetic checks cover selection, disabled sensors, failed reads, suspend, late polls and invalidation. Physical suspend, removal and a second GPU remain untested.

### Disk power observations

The standalone `procglass_windows_power_probe --measure` records 30 seconds without ProcGlass and 30 seconds with the default Windows recorder. The observer reads [DEVPKEY_Device_PowerData](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/devpkey-device-powerdata) from the Plug and Play device tree. It never requests a device power change. It checks the device instance ID before accepting a reading. The program labels disks by enumeration order for this run only. Ordinals are unrelated to physical disk numbers.

Each phase takes one initial reading and 120 more at 250 ms intervals. It counts observed transitions from D1, D2 or D3 to D0 on consecutive valid readings. An unknown power state, missed polling period or changed device interrupts the sequence and makes the trial incomplete. The [most recent Windows power state](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-cm_power_data_s) can miss brief transitions and does not directly measure spindle rotation or internal controller power saving. No standby policy was changed.

Windows 11 x64, 2026-12-15. An initial PowerShell survey using the PnP cmdlets missed 19 of 93 baseline readings and two of 93 with the recorder. The native Windows Clang Release trial used `CM_Get_DevNode_PropertyW` with the instance ID check. All three disks reported D0 on every poll, 121 readings per disk in each phase. The default recorder captured 29,905 ms. Separate physical disk counters advanced by 566 transfers on disk 1 and zero on disks 0 and 2 across both phases. A repeat under MSVC headless Release during other builds also recorded 726 valid D0 readings, no transitions and 29,900 ms of recorder history. Disk 1 advanced by 2,122 transfers, disks 0 and 2 by zero. Zero transfers on a disk does not show that it was in standby. The host supplied no low-power interval from which to test wakeup.

## Collection

The 0.13.28 sampler probe starts the production recorder with process capture enabled. Its main thread sleeps on standard input until after the build completes. It then requests one owned publication, destroys the recorder, and counts historical process names beginning with the given prefix. This measures a delayed reader without a running tray or renderer.

Use the native [Windows build prerequisites](../BUILDING.md#headless-builds-and-checks) and a separate build directory for the workload.

```powershell
cmake --preset windows-clang-headless-release
cmake --build --preset windows-clang-headless-release --target procglass_sampler_probe
cmake --preset windows-clang-headless-release -B build/windows-closed-build -DBUILD_TESTING=OFF
./build/windows-clang-headless-release/procglass_sampler_probe.exe clang
```

In another terminal, run the following build. Wait at least a second after it ends, then press Enter in the probe. For repetitions use `ninja -C build/windows-closed-build -t clean` on this dedicated workload directory before starting each run.

```powershell
cmake --build build/windows-closed-build --target procglass_windows procglass_presentation -j 8
```

Two paired runs reversed the order of the absent and sampler modes. After three seconds of sampler warm-up, each run measured eight idle seconds followed by the clean parallel build. The recorder had no reader for a further 1.2 seconds. CPU is the change in process processor time in milliseconds per wall second, including all threads. Working set includes shared mappings. Short CPU intervals are sensitive to Windows accounting granularity. Exact scheduler wakeups were unavailable. Frame tracing was off throughout.

| Mode | Idle CPU ms/s | Idle working set MiB | Build CPU ms/s | Build working set MiB | Build seconds |
| --- | ---: | ---: | ---: | ---: | ---: |
| Absent | — | — | — | — | 10.75, 10.84 |
| Recorder only | 7.80, 3.90 | 38.67, 38.58 | 9.77, 7.25 | 40.32, 40.18 | 11.20, 10.77 |

Both observations preserved full aggregate CPU coverage over the measured archive (23,406 and 22,907 ms). Of 47 and 46 process frames, 21 and 20 contained Clang processes with CPU readings. The maximum summed Clang CPU was 8.03 and 8.06 cores, respectively. Up to 16 matching processes appeared in a frame, including compiler drivers. These figures describe observable processes. Workers that finish between samples may be missed. The small build-time differences do not establish an overhead estimate.

## Desktop

Use the same parallel build as above. The Windows desktop probe links the production desktop objects with a separate entry point. Close any running live session first. Each mode opens the live timeline for 90 seconds. The scrub mode queues SDL mouse motion across the CPU plot at a nominal 30 Hz, with a four-second round trip. Events stay in the app. CPU measurements include the probe timer and exclude Explorer and the compositor.

```powershell
cmake --preset windows-clang-release
cmake --build --preset windows-clang-release --target procglass procglass_windows_scrub_probe
./build/windows-clang-release/procglass_windows_scrub_probe.exe visible
./build/windows-clang-release/procglass_windows_scrub_probe.exe scrub
```

For tray measurements launch the ordinary executable without arguments. Measure before the first open, launch it again to open the timeline, then close it with Escape and measure the hidden process. Set `PROCGLASS_TRACE_FRAMES=1` only for separate submission diagnostics. On Windows, direct stderr to a file handle when tracing. A slow pipe reader can substantially change frame pacing.

The two tray runs used `149cec4` with six default tray graphs. They shared a process across cold, open and hidden states. The two visible modes used `3a8cedc` with the corrected high-DPI startup size of 1,800 × 1,200 physical pixels and a 30-second history view. For each visible mode, one process warmed up for 32 seconds, then ran two eight-second idle observations, each immediately followed by the same eight-job build used for the recorder. The scrub run queued 2,687 motion events over 90 seconds. Frame tracing was off during timing.

| Mode | Idle CPU ms/s | Idle working set MiB | Build CPU ms/s | Build working set MiB | Build seconds |
| --- | ---: | ---: | ---: | ---: | ---: |
| Tray before opening | Below resolution twice | 48.00, 48.14 | 4.51, 13.93 | 48.08, 49.82 | 10.40, 11.22 |
| Tray after hiding | Below resolution twice | 97.93, 98.19 | 7.01, 3.07 | 98.12, 98.22 | 11.14, 10.19 |
| Visible idle | 93.70, 101.42 | 162.51, 165.84 | 179.27, 154.64 | 165.78, 165.89 | 10.63, 10.61 |
| Scrubbing | 138.43, 44.88 | 204.02, 204.17 | 151.01, 44.52 | 204.05, 203.31 | 10.76, 10.53 |

The short tray observations recorded no processor time increment, despite continuing sampler and shell work. Windows accounted for CPU in 15.625 ms steps in this run. The spread between scrubbing observations is large. These runs cannot establish a relative speed advantage or a tight CPU budget. The hidden process retained roughly 50 MiB more working set than the unopened tray, including loaded Vulkan and vendor modules. The original Plasma CPU-only memory budget does not describe this collector or desktop.

In separate diagnostics the cold tray and the hidden renderer submitted zero frames. From seconds 32 through 40 of the scrub trace, the app submitted 960 frames including 239 paint attempts with pointer input and recorded zero ImGui allocations. Live and replay from the MSVC 0.13.26 ZIP each submitted 960 frames from seconds 4 through 12 at the earlier 900 × 600 physical size. Submission counts do not measure compositor presentation. Six one-second WDDM samples during warm-up gave median busiest process engine usage of 2.38% visible and 6.72% scrubbing. The first visible reading included startup work.

### Isolated desktop repeat

Windows Clang Release 0.16.12 on 2026-12-15. Build `procglass_windows_scrub_probe` with the command above. Run `isolated-visible` and `isolated-scrub` separately. Each starts a private Windows desktop without switching the input desktop, uses default settings, and renders to a real 1,800 × 1,200 Vulkan window. A test callback replaces Explorer icon registration. The code still rasterizes icons and assembles tooltips. It reads and writes no user preferences. The regular `visible` and `scrub` modes retain the ordinary desktop behavior.

Each run lasted 90 seconds with frame tracing off. After 32 seconds of warm-up, each of two eight-second idle observations was followed by the same eight-job build in a fresh headless build tree. The five-minute reopen trial described below was recording in the tray in another process. Its CPU and memory are excluded from the measured process totals. It can still affect scheduling.

| Mode | Idle CPU ms/s | Idle working set MiB | Build CPU ms/s | Build working set MiB | Build seconds |
| --- | ---: | ---: | ---: | ---: | ---: |
| Visible | 15.61, 68.23 | 168.27, 171.98 | 100.50, 140.26 | 171.86, 172.21 | 12.44, 11.59 |
| Scrubbing | 44.84, 83.88 | 169.48, 173.20 | 120.13, 128.38 | 173.15, 173.32 | 12.10, 11.81 |

The visible and scrub runs submitted 10,676 and 10,688 frames, with 2,687 pointer events queued in the latter. The older interactive measurements above had a smaller visible working set and a larger scrub working set. CPU accounting varies considerably across runs. Different shell and compositor conditions prevent drawing a speedup conclusion. Submissions do not establish presentation to a physical monitor.

The `smoke` mode selects, hides and reopens the timeline in 11 seconds. The `reopen` mode runs for 310 seconds. It pins a sample around second 24, sends the first test tray click at second 27 and the second at 302. Both modes require actual frame submissions on each side of renderer teardown and a retained hardware reading and process frame at the pinned time. They fail on a desktop where the input misses the plot.

In the longer run the renderer released after 107 frames. The pin remained at 22,255 ms through both clicks. At 310,301 ms the new renderer had submitted 31 frames. The CPU history covered 296,396 ms of the retained 300,000 ms. This was a diagnostic run with `PROCGLASS_TRACE_FRAMES=1` and redirected stderr. The substantial trace overhead makes it unsuitable for timing comparisons. The short check passed on Clang and MSVC. Explorer registration is tested separately by `procglass_windows_tray_test --shell`. The two parts have not been tested together on the input desktop in this repeat.

### Longer tray observations

To resolve the short idle samples, a second live process at `c100bbf` stayed in the tray through a clean package build. During a 30-second segment of the eight-job build the app used 30.18 CPU ms/s. After the build it ran for 40 seconds without a window, opened and closed to the tray, then ran for another 40 seconds. These are single observations with tracing disabled. The [process cycle counter](https://learn.microsoft.com/en-us/windows/win32/api/realtimeapiset/nf-realtimeapiset-queryprocesscycletime) provides a second measure of work independent of the processor-time increments.

| State | Idle CPU ms/s | Million cycles/s | Working set MiB |
| --- | ---: | ---: | ---: |
| Before first open | 17.57 | 31.64 | 50.61 |
| After hiding | 15.22 | 27.60 | 97.44 |

Use the longer observations as a reference when testing future changes. Both states retained 14 WDDM engine counter instances. Across six additional one-second observations while hidden, the busiest instance reported 0.00% to two decimal places. Exact scheduler wakeups remain unmeasured.
