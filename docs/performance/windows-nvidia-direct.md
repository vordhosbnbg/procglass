# Direct NVIDIA counters on Windows

2026-12-16 · R-095 · ProcGlass 0.18.1–0.18.7 · Windows 11 Pro x64 build 26200 · one GeForce RTX 3080 Ti (GA102) at PCI `0000:03:00.0` · WDDM driver 616.64

**The [local Windows desktop](#desktop-build) and standalone probe acquire both 100 ms device counters directly, without loading CUPTI or NVPerf.** The [live results](#direct-six-second-captures) require a private, version-pinned profile prepared once from the SDK reference on this board. The [CUPTI build](windows.md#optional-windows-nvidia-recorder) remains available separately. Packages, permissions and one-second process engine estimates are unchanged.

## What the installed driver exposes

| Path | Observation on this machine |
| --- | --- |
| NVML | Under both ordinary and elevated tokens, `nvmlGpmQueryDeviceSupport` succeeded with support false. `nvmlDevicePerfMetricsGetSamples_v1` returned 3 (not supported) with zero samples. |
| NVAPI | `NvAPI_GPU_GetDynamicPstatesInfoEx` worked. Its [domain percentages](https://docs.nvidia.com/nvapi/struct_n_v___g_p_u___d_y_n_a_m_i_c___p_s_t_a_t_e_s___i_n_f_o___e_x.html) cover the previous second. Polling ten times per second cannot recover byte or instruction counts. |
| CUDA | The driver exports profiler controls. The documented [start and stop calls](https://docs.nvidia.com/cuda/cuda-driver-api/cuda_driver_api/group__CUDA__PROFILER.html) act on the current context. We found no named PM sampling interface equivalent to [CUPTI](https://docs.nvidia.com/cupti/api/group__CUPTI__PM__SAMPLING__API.html) in the installed CUDA driver exports. Dispatch tables can hide additional interfaces. |
| CUPTI 13.4.58 | Ordinary access failed at counter availability with error 35 (insufficient privileges). An elevated [ProcGlass probe](../../tools/windowsPmSupport.cpp) obtained both device metrics in one pass. No driver policy changed. |

### Driver observations

We launched only our own MSVC Release diagnostic under LLDB 23.1.4 with `--sample 0`. From the availability query through teardown we counted 15 WDDM escapes on the denied path and 272 on the elevated path. Several profiler control identifiers matched NVIDIA's [open Linux driver header](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrlb0cc/ctrlb0ccprofiler.h), including SM and hardware performance monitor reservations, binding and stream position updates. There were 195 register operation requests. The heavy trace delayed stop and the diagnostic rejected a short 61st trigger. These counts describe the call path only.

A focused run showed two locks returning to `nvcuda64.dll` during configuration, with mapped regions of 4 MiB and 4 KiB and corresponding unlocks. At entry to `nvperf_host.dll!NVPW_GPU_PeriodicSampler_DecodeCounters_V3` after stop, the smaller mapping reported 178,560 bytes. We copied that prefix of the larger mapping before the SDK decoded it. The offline result below confirms that those bytes contain the measurements. We never submitted private driver commands or replayed a register program.

This resembles the [Linux session](../../src/collect/linux/NvidiaSession.cpp). Its file descriptors, ioctl wrappers and memory mappings are platform specific. The [Linux generator](nvidia-profile-portability.md#linux-ampere-desktop-profiles) replaced the original private profile in 0.18.45. [Windows escapes](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/ns-d3dkmthk-_d3dkmt_escape) can carry driver-private data. Matching command identifiers alone cannot establish the Windows request layouts or ownership rules.

## Reproduce the two paired captures

Run from the repository root with Python 3.10 or later. Replay requires neither an NVIDIA GPU nor an SDK.

```sh
python tools/windowsPmPackets.py
python tests/WindowsPmPacketsTest.py
```

The [archive](windows-nvidia-packets-0.18.1.zip) contains two six-second captures, F and G. Each includes raw measurements (`.bin`), the diagnostic output (`-pm.txt`), independent D3D12 clock pairs (`-d3d.log`) and a CUDA workload record (`-worker.json`). It excludes driver binaries, configuration images and debugger logs. The [decoder](../../tools/windowsPmPackets.py) works from the packets alone. It uses the SDK output for comparison.

* Each trigger contains 93 little-endian 32-byte packets. The original Linux profile included an additional reference packet. This Windows configuration contains one timestamp, 80 distinct SMs and 12 distinct memory partitions. Packet order within a trigger varies.
* The time packet gives a sequence and a 64-bit end time. The sum of the SM counts times 128 gives predicated thread instructions. Both fields across the memory partitions sum to DRAM traffic in units of 128 bytes. These relationships apply only to this counter configuration.
* The first trigger supplies an end boundary. Its beginning is unusable. Compare the next 59 complete intervals and reject incomplete membership, repeated sequences, missing triggers and irregular GPU spacing. Every adjacent GPU boundary was exactly 100,000,000 ns apart.

| Observation | F | G |
| --- | ---: | ---: |
| Exact instruction and byte pairs versus CUPTI | 59/59 | 59/59 |
| SDK interval range (ns) | 99,997,721–99,997,722 | 99,997,698–99,997,700 |
| GPU elapsed time minus SDK elapsed time over 59 intervals (ns) | 134,412 | 135,756 |
| Median absolute D3D12 versus SDK boundary difference (ns) | 826 | 805 |
| Maximum absolute difference across 60 boundaries (ns) | 34,323 | 40,287 |

### Independent time mapping

An ordinary process created a D3D12 direct queue on the same adapter LUID. It checked the [timestamp frequency](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandqueue-gettimestampfrequency) (1 GHz here), recorded 400 [GPU and CPU clock pairs](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandqueue-getclockcalibration) with a 50 ms sleep between calls and bracketed each call with QueryPerformanceCounter (10 MHz). The SDK's own clock markers also fell inside their QPC brackets.

Replay maps each observed GPU boundary using the two surrounding clock pairs. It requires increasing clocks, a matching adapter and frequencies, and a bracket at most 100 ms wide. It rejects a disagreement over 1 ms as a mismatched reference. The measured differences describe agreement between two mappings. They do not establish absolute accuracy or live delivery latency. A fixed offset at the first trigger would have accumulated the elapsed differences above.

### Workload and attribution limits

The [ordinary CUDA worker](../../tools/windowsPmCalibration.py) alternated idle, arithmetic, streaming and mixed work ten times. In two earlier trials a command crossed a window boundary as the board clock rose. We excluded both from calibration. For F and G the worker also issued mixed work until 750 ms after start, finishing at 751.1 and 752.8 ms respectively. The scored schedule began at 1,010 ms. All 80 commands fit their assigned windows.

Using the [independent instruction and byte reference](windows.md#independent-nvidia-counter-calibration), median deviations after subtracting median idle traffic were as follows.

| Workload | F instructions | F bytes | G instructions | G bytes |
| --- | ---: | ---: | ---: | ---: |
| Arithmetic | 0.00% | +0.49% | −0.22% | +2.26% |
| Streaming | 0.00% | +0.05% | −9.13% | +2.77% |
| Mixed | 0.00% | +0.11% | +2.99% | +1.44% |

Median instructions during worker idle windows rose from zero in F to 801,546,880 in G. Individual streaming instruction deviations in G reached +199%. Both decoders counted the same device activity, including unrelated work. Keep contributor evidence independent. These packets cannot identify a PID.

## Direct lease experiment

2026-12-16 · 0.18.2 · Same Windows build, board and driver. **A standalone process reserved and bound both counter resources and released them without loading CUPTI or NVPerf.** Acquiring the lease does not produce measurements. The device-wide counters remain disabled in the default desktop.

The [probe](../../tools/windowsPmDirect.cpp) is a test executable built by the MSVC headless presets. Run `procglass_windows_pm_direct --self-test` to exercise simulated failures without contacting the GPU. The following commands are opt-in hardware checks. They use the current token and never change access policy.

| Mode | Observed on the tested board |
| --- | --- |
| `--lease`, ordinary | Windows returned success for the escape, but NVIDIA rejected profiler creation with `ffffffcb`. No reservations were attempted. The reference diagnostic reported CUPTI error 35 under the same token. |
| `--partial`, elevated | Reserved the SM performance monitors, released them, freed the profiler and closed the device and adapter. |
| `--hold`, elevated | Bound the SM and hardware performance monitors for five seconds. The driver reported 256 high-speed credits. This is a capacity query, not measured GPU activity. |
| Concurrent elevated `--lease` | Profiler creation succeeded. The SM reservation returned driver status `ffffffed` and resource manager status `63` (hex). The contender released only its own profiler. |
| Elevated `--lease` after the hold | Both reservations, binding, capacity query, unbinding, both releases and teardown succeeded. |

The probe matches a single hardware adapter by vendor, device, subsystem, revision and driver version. It opens that LUID and creates its own [WDDM device](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/nf-d3dkmthk-d3dkmtcreatedevice). The private [escape](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/nf-d3dkmthk-d3dkmtescape) layout, device client selector and object lifecycle came from observing our own diagnostic at entry and return. The driver supplies the profiler handle each time. The [reservation and release controls](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrlb0cc/ctrlb0ccprofiler.h) match the published NVIDIA identifiers. No power features or hardware registers were programmed by this probe.

The Release executable had 58 imports across 11 DLLs and no delay imports (PE evidence `ev_4fc93df2336f7752a6f41a3ae99f54a6de54c23296689878c43889b96a052e5e`). An independent module snapshot during the hold also showed no CUDA, CUPTI, NVPerf or NVML library. The simulated transport tests each failed acquisition and release step, reverse cleanup, repeated close and partial destruction. The native tests used MSVC Release. Debug and Release each passed 27/27 headless CTests.

## Direct six-second captures

2026-12-16 · 0.18.3 · **MSVC Release and Debug each captured 60 real GPU triggers through WDDM.** The first boundary has no trusted start. Each remaining pair was exactly 100,000,000 GPU ns apart. The probe stopped the counters, drained 178,560 bytes, checked for overflow, acknowledged the bytes, unbound the resources and released both mappings. It wrote the copied buffer after teardown. These batch runs do not measure live update latency.

### Requirements and boundaries

* This is a local hardware experiment. The ordinary build supports `--buffers` for a mapping and empty-stream check. Live sampling requires a separate build with the approved private profile, the matching physical GPU, PCI address, video BIOS and driver, and counter permission. NVML checks the board identity. The standard desktop and installer omit the profile.
* To prepare the profile once, we observed our own reference diagnostic configuring the two selected device counters via CUPTI 13.4.58. Two independent captures of the PM configuration were byte-identical. We inspected driver results on a third run. Two optional, all-or-none batches received [insufficient permissions](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/615.71.09/src/common/sdk/nvidia/inc/nvstatuscodes.h) even in the reference tool. A focused trace confirmed the reference still completed 60 triggers. We excluded both rejected batches entirely. Full debugger traces disturbed stop timing and were used only to inspect setup and cleanup.
* The remaining 60 batches cover setup, credits, start, stop and reset. The build pins the local profile by SHA-256. It contains the original board identity and only the selected performance monitor settings. It is excluded from Git. The probe cannot accept new settings at runtime. NVIDIA's [PM interface](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/615.71.09/src/common/sdk/nvidia/inc/ctrl/ctrlb0cc/ctrlb0ccprofiler.h) validates these operations against held reservations. A failed operation aborts the capture. No power controls or driver policy changes are required.
* Windows owns the two backing allocations. The probe [creates](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/nf-d3dkmthk-d3dkmtcreateallocation2), [makes resident](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/nf-d3dkmthk-d3dkmtmakeresident) and [maps](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/nf-d3dkmthk-d3dkmtlock2) them using a fresh device. It checks channel zero, the exact stream address, a 4 MiB ring and a 4 KiB status page before use. Detaching before explicit unbinding made the later unbind fail with resource manager status `3f`. Unbinding first gave clean teardown and repeated acquisition.
* An ordinary run failed at profiler creation. The build without the local profile rejected capture before opening a device. CMake rejected a different profile. Release PE evidence `ev_a9c936986350bc05a17cb6c80d57314c713ccdab91522cf98041712e456092bb` contained 73 imports across 11 DLLs and no delay imports. During both live runs the sampler's module snapshots contained NVML and no CUDA, CUPTI or NVPerf DLLs. A separate CUDA process generated work.

### Run and replay

From an MSVC developer shell on the qualified host, use a separate build tree and a fresh output filename. The private file must already exist. The compiler embeds it in this private build.

```powershell
$profile = (Resolve-Path build/direct-nvidia/ga102-616.64-accepted.inc).Path
cmake --preset windows-msvc-headless -B build/pm-direct "-DPROCGLASS_WINDOWS_PM_PROFILE:FILEPATH=$profile"
cmake --build build/pm-direct --config Release --target procglass_windows_pm_direct
& build/pm-direct/Release/procglass_windows_pm_direct.exe --capture build/pm-test.bin
```

The [paired results](windows-nvidia-direct-0.18.3.zip) contain the raw buffers, diagnostic logs, D3D12 clock pairs, module names and worker records. Run `python tools/windowsPmPackets.py --direct` or `python tests/WindowsPmPacketsTest.py` without any SDK or local profile. The [calibration worker](../../tools/windowsPmCalibration.py) accepts `--direct` to synchronize to the probe's QPC start bracket. The first mapped boundary was 9,915 ns (Release) and 6,529 ns (Debug) after the nominal first deadline. Each worker completed all 40 scheduled commands inside its assigned intervals. The independent [workload comparison](#workload-and-attribution-limits) yielded these median deviations after subtracting idle activity.

| Workload | Release instructions | Release bytes | Debug instructions | Debug bytes |
| --- | ---: | ---: | ---: | ---: |
| Arithmetic | +0.027% | +2.114% | +0.027% | +2.214% |
| Streaming | +0.318% | +0.199% | −0.068% | +0.197% |
| Mixed | +0.004% | +0.184% | +0.023% | +0.184% |

Individual deviations reached +10.90% for streaming instructions and +10.41% for arithmetic bytes. This is a whole-device measurement. A worker that generated a burst cannot claim all activity in the interval.

## Five minutes through the direct driver

2026-12-16 · 0.18.4 · Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64, local MSVC headless Release. The standalone sampler accumulated 3,001 triggers (one baseline and 3,000 scored intervals) on the running desktop. This run checks continuity and delivery. The shorter paired runs above check the workload response.

The 4 MiB ring wrapped twice during 8,930,976 bytes of recording. The probe requested the available byte count after each 10 ms sleep, copied at most the reported count into preallocated storage and acknowledged only copied bytes. It recorded QPC after each acknowledgement. Replaying all 279,093 raw packets verified membership, sequence and exactly 100,000,000 GPU ns between consecutive triggers. Use the first acknowledgement covering the final byte of a trigger. For example, trigger 747 arrived in two reads of 2,752 and 224 bytes.

Against 9,614 D3D12 clock pairs, delivery after each measured end took 9.916 ms at p50, 17.945 ms at p95, 25.247 ms at p99 and 35.903 ms maximum. Zero of 3,000 exceeded 100 ms. The longest interval between clock pairs was 51.069 ms. All 3,002 byte acknowledgements completed, no overflow was reported, and a subsequent six-second capture succeeded. These times cover copying and acknowledging bytes. Offline decoding, history publication and drawing are separate costs.

The Release binary had 80 imports across 11 DLLs and no delay imports (PE evidence `ev_15d71ccf82c6b4276e6e4c6700d6678018c2ac2d9184664c6868ddc93153d5d1`). The live module sample showed NVML, with no CUDA, CUPTI or NVPerf DLLs.

The [portable record](windows-nvidia-sustained-0.18.4.zip) retains all 3,001 decoded triggers, the raw file SHA-256, command and acknowledgement log, clock pairs and a module snapshot. Replay it with `python tools/windowsPmPackets.py --sustained`. The uncompressed packet file is local. The [clock observer](../../tools/windowsPmClock.cpp) runs separately and uses the same D3D12 mapping as the paired runs. The sustained experiment used its standalone Clang build at 25 ms sleeps with a 314-second deadline. The checked-in MSVC target accepts the duration on the command line.

To repeat on the matching host, build the local profile target above and `procglass_windows_pm_clock` in the same tree. Start the clock command in an ordinary shell and the sampler in a second shell with counter access within ten seconds. These examples use Command Prompt redirection to preserve the raw text. Use a fresh basename each time.

```bat
build\pm-direct\Release\procglass_windows_pm_clock.exe 320 > build\direct-d3d.log
build\pm-direct\Release\procglass_windows_pm_direct.exe --stream build\direct.bin 300 > build\direct-pm.txt
```

After both exit, `python tools/windowsPmPackets.py --stream 300 build/direct` checks the raw stream and paired clocks. Rollover with a functioning reader does not exercise forced overflow. Recovery from overflow, suspend, device loss and desktop resource costs remain unqualified.

## Forced overflow

0.18.5 · MSVC Release with the pinned profile. The [diagnostic](../../tools/windowsPmDirect.cpp) and the [driver implementation](../../src/collect/windows/NvidiaDirectDriver.hpp) now have separate lifetimes for the program, lease, mappings and device. The ring cursor advances only after acknowledgement, independently of the size of the caller’s destination buffer.

With counter access, `--overflow` left the 4,194,304-byte ring unread for 145 seconds at 29,760 bytes/s. The driver reported overflow on the first poll. No bytes were consumed. Stop, reset, unbind, detach, both resource releases and device close succeeded. A new `--stream FILE 6` run acquired 181,536 bytes. The independent Python decoder verified 61 consecutive triggers spanning exactly 6,000,000,000 GPU ns. A lost session requires a fresh baseline.

## Mapping triggers to history

0.18.6 · The [GA102 parser](../../src/collect/Ga102Packets.hpp) checks the expected 80 SMs, 12 DRAM partitions and time packet. At this stage only the Linux profile had the additional reference packet. The [Windows decoder](../../src/collect/windows/NvidiaDirectRecords.hpp) retains one incomplete 2,976-byte trigger, eight clock pairs and four output rows. It interpolates each GPU timestamp once between adjacent calibration points at most 100 ms apart. The measured GPU duration determines the rate. The mapped Windows times place both counters on the timeline.

The [fixture](../../tests/WindowsCountersTest.cpp) split 3,001 triggers at varying byte offsets, including 2,752 + 224, and delayed each tail by 50 ms. All 3,000 intervals shared their correct edges with zero first-party C++ allocations. Duplicate or unexpected packets, skipped triggers, time jumps, sleep and excessive bracket width invalidated the session.

## Desktop build

0.18.7 · The private desktop and the diagnostic share the same program and lease. The [session](../../src/collect/windows/NvidiaDirectSession.cpp) requires the recorder’s selected adapter LUID, a single hardware adapter and the exact identity checks above. A D3D12 queue on that adapter supplies clock pairs without submitting rendering commands. The [session decision](../architecture/0007-windows-nvidia-sessions.md) keeps the profiler off the UI and ordinary recorder threads.

From an x64 MSVC developer shell, with the original profile already present and ordinary desktop build prerequisites installed, use a dedicated local directory.

```powershell
$profile = (Resolve-Path build/direct-nvidia/ga102-616.64-accepted.inc).Path
cmake --preset windows-msvc-package -B build/windows-msvc-direct -DPROCGLASS_WINDOWS_PACKAGE=OFF "-DPROCGLASS_WINDOWS_PM_PROFILE:FILEPATH=$profile"
cmake --build build/windows-msvc-direct --config Release
cmake --build build/windows-msvc-direct --config Release --target procglass_windows_scrub_probe procglass_windows_sleep_probe
ctest --test-dir build/windows-msvc-direct -C Release --output-on-failure
.\build\windows-msvc-direct\Release\procglass.exe
```

This executable embeds the local profile. Keep it private. The package preset supplies the desktop dependencies and static runtime. The explicit override turns packaging off. CMake rejected packaging, simultaneous CUPTI selection and an unrecognized profile. Installation omits the private executable. Standard builds leave out both optional backends. The direct build needs no CUDA or CUPTI SDK.

Exit any existing instance from the tray first. Select one supported GPU chart. In **Settings**, enable **NVIDIA performance counters** beside the **Direct driver** label. The build saves `NvidiaDirectCounters` independently of the CUPTI opt-in. The initial setting is off. The switch never requests elevation. This host required counter permission. Each session drains at 50 ms deadlines to bracket 100 ms triggers despite timer jitter. Each drain has 11,904 bytes of scratch space. Denial, contention, malformed packets, overflow or a lost clock bracket end the attempt. The standard busy chart remains usable, and switching off and on requests a new baseline. Execution and bandwidth share the GPU interval. WDDM process estimates retain their own one-second observation windows.

### Native checks

* In the direct MSVC Release build, the [recorder test](../../tests/WindowsRecorderTest.cpp) with `--require-nvidia-fallback` completed 46 scans in four seconds both under an ordinary token and as an elevated contender. No counter intervals appeared. With access, `--require-nvidia` produced 34 and 37 updates across two sessions. A live module snapshot of the active recorder contained D3D12 and NVML and no CUDA, CUPTI or NVPerf DLL.
* `--nvidia-five-minutes` ran with 100 ms process scans. Over 310 seconds the reader observed 3,096 updates with no skips, 3,001 retained pairs and an unchanged one-interval tray copy. A second session added 36 updates after a toggle. Retention uses elapsed time, so the interval straddling the cutoff can be present.
* The [private Vulkan probe](../../tools/windowsScrubProbe.cpp) simulates shell notifications without changing saved preferences. At 500 ms process cadence, `smoke --nvidia` restored the 754 ms pin with both counters measured. Busy time was still in its independent startup gap. At 100 ms, `reopen-fast --nvidia` ran for 310.101 seconds, including a hide and reopen. It retained 300,000 ms of CPU coverage. At the restored 21.749 s pin, slot zero showed 0.147% execution, 1.094% DRAM bandwidth and 28% busy with hardware and process history available. A module snapshot during this desktop run contained Vulkan, D3D12 and NVML, with no CUDA, CUPTI or NVPerf DLL.
* The 0.18.7 C++ decoder replayed the local 8,930,976-byte [sustained stream](#five-minutes-through-the-direct-driver) after verifying its archived SHA-256. A separate test harness supplied bytes acknowledged by each recorded D3D12 pair, starting at the last pair before profiling. Across 9,191 drains, including two with partial records, all 3,000 pairs of counts and both millisecond edges matched the independent Python decoder and clock mapping. This was an offline comparison using the recorded clock cadence.
* The direct MSVC desktop passed 37/37 CTests in Debug and Release. The separate CUPTI Release desktop passed 37/37. Windows Clang desktop Debug passed 36/36 and Release 37/37. The MSVC package preset passed 37/37. [CI for the integration commit](https://github.com/vordhosbnbg/procglass/actions/runs/49845902560) passed both Linux Clang configurations, Windows MSVC Debug and Release, the older network fallback, package checks and fresh-runner installation.
* The [sleep observer](../../tools/windowsSleepProbe.cpp) ran with `--observe-nvidia` using the [temporary plan and wake timer](windows.md#sleep-and-automatic-resume). Windows reported S3 from 16:21:42.337 to 16:22:17.315 UTC on 2026-12-16, with zero hibernation reads and writes. The machine woke before the timer deadline. The source was unknown. The timer was cleared, the original plan restored and the temporary plan removed. The observer measured 29,658 ms suspended. After trimming the edges, both 27,766 ms gaps were empty, and both pre-sleep pins survived. The direct 100 ms recorder resumed all 14 sources and the ordinary 500 ms control all 12. The second session was active at 10 and 26 seconds after resume, with both old and fresh intervals readable.

## Desktop costs

2026-12-16 · R-005 · 0.18.7 (`5028000`) · Windows 11 Pro x64 build 26200, Core i7-5820K, RTX 3080 Ti, NVIDIA 616.64. One pass with the local MSVC Release desktop, five minutes of retention and 100 ms hardware deadlines. [Measurements, native checks and timestamps](windows-nvidia-direct-costs-0.18.7.zip) include CPU time, memory, recorder timer expirations, process scans, GPU batches and overruns, frame submissions, busiest WDDM engine and a separate board power log. Columns give **off / on** for the same executable with profiling access.

The [cost driver](../../tools/windowsCosts.py) ran the absent control once. In each active mode it ran both process periods, profiling first at 500 ms and last at 100 ms. The probes ran elevated on an isolated desktop with simulated shell notifications. The ordinary workload and power observer ran separately. Each active run warmed up for 12 seconds. Hidden mode first showed a rendered window for three seconds. Every profiled query required an active session. Eight idle seconds preceded a fresh eight-way Windows Clang headless Release build of `procglass_windows` and `procglass_presentation`. The final mixed window followed two seconds of warm-up with 40 CPU, disk, loopback and GPU bursts alternating with 40 idle slots over eight seconds. The archive includes the mixed windows and sampler publication measurements. The control recorded 41.3 W idle and a 12.927 s build.

**Keep direct profiling off by default.** At 500 ms, the unopened tray used 44.84 / 129.13 MiB private memory and 50.89 / 105.46 MiB working set. Board power was 34.83 / 41.53 W. At 100 ms the corresponding private memory was 79.58 / 165.43 MiB and power was 34.97 / 42.98 W. The visible and scrubbing trials sustained at least 119.6 frames/s rounded to one decimal place. In the 500 ms scrubbing trial the busiest WDDM engine rose from 5.9% to 23.5% during idle and from 9.1% to 24.4% during mixed work. The direct session adds a D3D12 device and queue alongside the mapped buffers and the driver’s own allocations. Closing the timeline stops frame submission. It does not release a requested profiling lease. Turn the switch off for that.

Timer wakes count the recorder timer. Direct profiling schedules 20 extra drain deadlines each second. Total scheduler wakeups were unavailable. RSS is the working set. GPU % is the process’s busiest WDDM engine over observed time. A dash means no engine observation. Power is the median of one-second NVML samples between the two performance-counter timestamps. It includes other GPU clients. The 500 ms mixed sampler reading of 88.5 W and the 100 ms idle scrub reading of 63.8 W include other activity. The desktop baseline changed during testing, and short CPU windows can round down to zero in Windows process accounting. Treat differences as observations from individual pairs. The [earlier CUPTI results](windows.md#windows-nvidia-recording-costs) used different desktop conditions.

### Idle

| Mode | Process ms | CPU ms/s | RSS MiB | Private MiB | Timer wakes/s | Frames/s | GPU % | Board W |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Sampler | 500 | 17.6 / 13.6 | 46.0 / 101.3 | 43.0 / 126.9 | 10.0 / 10.0 | 0.0 / 0.0 | — / — | 40.3 / 43.8 |
| Sampler | 100 | 58.4 / 74.1 | 58.5 / 114.6 | 76.8 / 162.6 | 10.2 / 10.4 | 0.0 / 0.0 | — / — | 39.6 / 45.6 |
| Tray before open | 500 | 30.9 / 40.9 | 50.9 / 105.5 | 44.8 / 129.1 | 12.8 / 13.3 | 0.0 / 0.0 | — / — | 34.8 / 41.5 |
| Tray before open | 100 | 61.7 / 52.6 | 64.5 / 119.1 | 79.6 / 165.4 | 12.7 / 13.3 | 0.0 / 0.0 | — / — | 35.0 / 43.0 |
| Hidden | 500 | 3.9 / 0.0 | 108.5 / 161.6 | 95.7 / 187.4 | 13.8 / 13.8 | 0.0 / 0.0 | — / — | 47.4 / 42.3 |
| Hidden | 100 | 40.5 / 59.8 | 137.9 / 188.6 | 166.9 / 256.8 | 12.6 / 13.6 | 0.0 / 0.0 | — / — | 39.3 / 41.7 |
| Visible | 500 | 100.3 / 142.7 | 174.9 / 196.2 | 205.2 / 231.9 | 12.6 / 14.1 | 120.0 / 120.1 | 5.2 / 12.3 | 43.6 / 48.0 |
| Visible | 100 | 127.3 / 148.5 | 201.4 / 222.8 | 274.9 / 301.2 | 11.9 / 10.9 | 120.0 / 120.1 | 5.6 / 11.1 | 45.7 / 48.4 |
| Scrubbing | 500 | 150.5 / 152.4 | 175.5 / 197.0 | 205.8 / 232.5 | 12.2 / 13.5 | 120.0 / 120.0 | 5.9 / 23.5 | 44.9 / 48.7 |
| Scrubbing | 100 | 135.0 / 148.5 | 202.0 / 223.9 | 275.7 / 301.9 | 12.0 / 11.7 | 120.0 / 120.0 | 4.5 / 5.6 | 42.7 / 63.8 |

### Parallel build

| Mode | Process ms | CPU ms/s | RSS MiB | Private MiB | Timer wakes/s | Frames/s | GPU % | Board W | Build s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Sampler | 500 | 11.3 / 24.2 | 46.1 / 102.1 | 43.0 / 127.5 | 10.1 / 10.0 | 0.0 / 0.0 | — / — | 40.1 / 44.0 | 12.38 / 12.22 |
| Sampler | 100 | 60.2 / 78.5 | 69.0 / 115.8 | 85.0 / 162.8 | 10.0 / 10.5 | 0.0 / 0.0 | — / — | 39.8 / 43.7 | 12.96 / 12.34 |
| Tray before open | 500 | 28.1 / 39.9 | 53.6 / 106.4 | 47.0 / 129.7 | 12.6 / 13.0 | 0.0 / 0.0 | — / — | 35.5 / 41.2 | 12.77 / 13.28 |
| Tray before open | 100 | 72.1 / 61.5 | 75.2 / 129.8 | 87.9 / 173.5 | 11.2 / 11.7 | 0.0 / 0.0 | — / — | 35.5 / 42.1 | 12.91 / 13.18 |
| Hidden | 500 | 13.5 / 3.8 | 109.3 / 162.5 | 95.8 / 188.2 | 12.5 / 12.6 | 0.0 / 0.0 | — / — | 39.3 / 42.0 | 12.67 / 12.48 |
| Hidden | 100 | 60.6 / 57.3 | 146.8 / 198.4 | 172.3 / 263.1 | 11.6 / 11.4 | 0.0 / 0.0 | — / — | 38.9 / 41.4 | 13.38 / 13.04 |
| Visible | 500 | 144.4 / 117.8 | 176.0 / 197.4 | 205.9 / 232.7 | 12.6 / 12.3 | 119.8 / 119.6 | 4.8 / 11.2 | 44.2 / 47.3 | 13.01 / 13.34 |
| Visible | 100 | 136.0 / 133.8 | 204.3 / 225.6 | 275.4 / 301.6 | 11.3 / 11.5 | 120.0 / 120.0 | 5.4 / 10.1 | 43.6 / 48.1 | 13.04 / 13.10 |
| Scrubbing | 500 | 119.3 / 158.6 | 176.7 / 198.0 | 206.4 / 232.9 | 12.4 / 12.7 | 120.0 / 120.0 | 5.7 / 21.3 | 45.1 / 48.1 | 13.07 / 13.87 |
| Scrubbing | 100 | 210.4 / 165.8 | 204.5 / 226.3 | 275.6 / 301.8 | 12.0 / 11.4 | 120.0 / 120.0 | 4.6 / 6.9 | 42.8 / 48.1 | 12.97 / 13.03 |

### Mixed work

| Mode | Process ms | CPU ms/s | RSS MiB | Private MiB | Timer wakes/s | Frames/s | GPU % | Board W |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Sampler | 500 | 13.7 / 17.6 | 46.3 / 102.3 | 43.0 / 127.5 | 10.1 / 10.1 | 0.0 / 0.0 | — / — | 43.4 / 88.5 |
| Sampler | 100 | 52.6 / 64.3 | 69.9 / 116.9 | 85.0 / 163.0 | 10.6 / 10.4 | 0.0 / 0.0 | — / — | 45.3 / 46.5 |
| Tray before open | 500 | 30.9 / 31.2 | 53.7 / 106.5 | 47.0 / 129.7 | 13.1 / 13.0 | 0.0 / 0.0 | — / — | 35.7 / 44.4 |
| Tray before open | 100 | 42.5 / 50.1 | 76.2 / 130.6 | 87.9 / 173.5 | 12.8 / 12.7 | 0.0 / 0.0 | — / — | 39.9 / 45.0 |
| Hidden | 500 | 0.0 / 1.9 | 109.7 / 162.7 | 96.0 / 188.2 | 13.2 / 12.2 | 0.0 / 0.0 | — / — | 40.9 / 42.6 |
| Hidden | 100 | 42.4 / 54.0 | 147.6 / 199.1 | 172.3 / 263.1 | 11.1 / 13.6 | 0.0 / 0.0 | — / — | 39.3 / 44.6 |
| Visible | 500 | 79.2 / 79.1 | 176.5 / 197.9 | 205.9 / 232.8 | 11.9 / 13.7 | 120.0 / 120.0 | 4.3 / 14.5 | 45.4 / 48.7 |
| Visible | 100 | 63.7 / 59.8 | 206.2 / 227.8 | 275.7 / 302.0 | 12.2 / 11.4 | 120.0 / 120.0 | 5.6 / 13.1 | 44.8 / 48.7 |
| Scrubbing | 500 | 65.6 / 75.2 | 177.1 / 198.6 | 206.4 / 233.1 | 11.9 / 13.3 | 120.0 / 120.0 | 9.1 / 24.4 | 45.8 / 48.7 |
| Scrubbing | 100 | 52.1 / 73.3 | 206.5 / 228.1 | 275.8 / 301.8 | 13.2 / 12.3 | 120.0 / 120.0 | 6.1 / 8.5 | 43.0 / 50.4 |

## Scope

The [profile portability investigation](nvidia-profile-portability.md) compares Windows with Linux and maps logical SM IDs to the measured packet layout.

Only the private build on this exact board, driver and Windows installation was qualified. Device removal, other hardware, driver updates and physical multi-adapter selection remain untested. This work does not change Windows process attribution, the standard desktop or release packages.

### Local evidence identifiers

These are PE export inventories for the installed files. The paired measurements above provide the separate runtime evidence.

| File | Export entries | Evidence ID |
| --- | ---: | --- |
| `nvcuda64.dll` | 765 | `ev_694568fb21786597657bac6adbda63226d8f662aa2ed2830ed81b68206fd9074` |
| `nvml.dll` | 431 | `ev_94ea6bf3328910973750896508bc7ce3743a98cbf6f1e2936be6e8125b5e4fd9` |
| `nvapi64_impl.dll` | 2 | `ev_fee465efe06acd93281a4e7500922fcd6487148d632887206b0629f4dcc34fb7` |
| `cupti64_2026.3.0.dll` | 219 | `ev_b99b3c40fd3871d96a79c2c56b883da307ace1275e12cb259793763df6e11c16` |
| `nvperf_host.dll` | 408 | `ev_0692145870bfcc3aeb54b7c97d8b1ff425d09e24d2e97ba6c70b557fc8620f7d` |
