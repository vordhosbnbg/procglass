# Direct NVIDIA counters on Windows

2026-12-16 · R-095 · ProcGlass 0.18.1 · Windows 11 Pro x64 build 26200 · one GeForce RTX 3080 Ti (GA102) at PCI `0000:03:00.0` · WDDM driver 616.64

**We can acquire a profiling lease, decode archived counters and place their timestamps on the Windows timeline without the NVIDIA profiler SDK.** The original paired captures used CUPTI for live sampling. The [optional Windows collector](windows.md#optional-windows-nvidia-recorder), packages, permissions and one-second process engine estimates are unchanged.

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

This resembles the [Linux session](../../src/collect/linux/NvidiaSession.cpp). Its file descriptors, ioctl wrappers, memory mappings and [private profile pinned to 620.85.02](../../cmake/NvidiaCounters.cmake) are platform specific. [Windows escapes](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmthk/ns-d3dkmthk-_d3dkmt_escape) can carry driver-private data. Matching command identifiers alone cannot establish the Windows request layouts or ownership rules.

## Reproduce the two paired captures

Run from the repository root with Python 3.10 or later. Replay requires neither an NVIDIA GPU nor an SDK.

```sh
python tools/windowsPmPackets.py
python tests/WindowsPmPacketsTest.py
```

The [archive](windows-nvidia-packets-0.18.1.zip) contains two six-second captures, F and G. Each includes raw measurements (`.bin`), the diagnostic output (`-pm.txt`), independent D3D12 clock pairs (`-d3d.log`) and a CUDA workload record (`-worker.json`). It excludes driver binaries, configuration images and debugger logs. The [decoder](../../tools/windowsPmPackets.py) works from the packets alone. It uses the SDK output for comparison.

* Each trigger contains 93 little-endian 32-byte packets. The [Linux decoder](../../src/collect/linux/NvidiaRecords.hpp) expects an additional reference packet. This Windows configuration contains one timestamp, 80 distinct SMs and 12 distinct memory partitions. Packet order within a trigger varies.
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

## Next decision

Establish a version-checked configuration, mapping ownership, stream drain, overflow detection, clock recovery after sleep and reliable teardown. Require five-minute live comparisons, ordinary fallback and R-005 costs before enabling a backend. Neither the tested driver nor the packet format establishes support for any other board or driver.

### Local evidence identifiers

These are PE export inventories for the installed files. The paired measurements above provide the separate runtime evidence.

| File | Export entries | Evidence ID |
| --- | ---: | --- |
| `nvcuda64.dll` | 765 | `ev_694568fb21786597657bac6adbda63226d8f662aa2ed2830ed81b68206fd9074` |
| `nvml.dll` | 431 | `ev_94ea6bf3328910973750896508bc7ce3743a98cbf6f1e2936be6e8125b5e4fd9` |
| `nvapi64_impl.dll` | 2 | `ev_fee465efe06acd93281a4e7500922fcd6487148d632887206b0629f4dcc34fb7` |
| `cupti64_2026.3.0.dll` | 219 | `ev_b99b3c40fd3871d96a79c2c56b883da307ace1275e12cb259793763df6e11c16` |
| `nvperf_host.dll` | 408 | `ev_0692145870bfcc3aeb54b7c97d8b1ff425d09e24d2e97ba6c70b557fc8620f7d` |
