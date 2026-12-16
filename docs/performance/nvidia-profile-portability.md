# Which NVIDIA counter settings can ProcGlass reuse?

2026-12-16 · Follow-up to [R-095](../ROADMAP.md#r-095--investigate-direct-windows-nvidia-counters-without-cupti) · Windows 11 Pro x64 build 26200, RTX 3080 Ti (GA102), driver 616.64

**A common decoder and repeated settings are practical. A portable direct driver program is still unproven.** Neither a matching product name nor the right number of cores establishes which counter units are present. The desktop keeps its original checks. These experiments used the [qualified Windows program](windows-nvidia-direct.md#desktop-build) and did not program an unknown GPU.

## What Linux already solved

The [Linux backend](../../src/collect/linux/NvidiaSession.cpp) obtains the device profiling resources through the installed driver and uses no profiling SDK at runtime. Its [build](../../cmake/NvidiaCounters.cmake) pins a local program by digest. Startup requires a single matching device at the expected PCI location, GPU UUID, video BIOS, firmware and driver 620.85.02. We had already solved SDK-free sampling on one board. The Linux private program was unavailable in this Windows checkout, so this comparison covers the checked-in source and documented behavior.

The [shared parser](../../src/collect/Ga102Packets.hpp) validates 80 streaming multiprocessors (SMs), 12 memory partitions and a timestamp per trigger. Linux also requires one reference packet, giving 94 packets versus 93 on Windows. The two collectors distribute the same 256 stream credits differently. Linux assigns two to the reference source and Windows assigns none. Resource ownership, clock calibration and driver calls remain platform-specific.

## Chip schedules and device programs

0.18.9 · NVIDIA’s [configuration guide](https://docs.nvidia.com/cupti/13.4.0/main/main.html#configuration) permits reusing a CUPTI configuration image for the same chip and metric list. That image schedules the metrics. The direct driver also needs an ordered program for the active hardware units. We tested the two questions separately.

The optional [SDK diagnostic](../../tools/windowsPmSupport.cpp) uses `sm__thread_inst_executed_pred_on_realtime.sum` and `dram__bytes.sum`. With CUPTI 13.4.58, `--catalog` enumerated 31 chip names without initializing CUDA or reading a device. For each single-pass, device-wide pair it built the image twice and compared the bytes against the first image for every other accepted chip. Each repeat matched. All 27 distinct chip names produced different images, even within a size group. The diagnostic keeps at most 128 entries and 16 MiB of distinct images in memory and prints only the comparison results and metadata.

| Image bytes | Chip names | Count |
| ---: | --- | ---: |
| 2,072 | TU102, TU104, TU106, TU116, TU117 | 5 |
| 1,896 | GA100, GA102, GA103, GA104, GA106, GA107, GH100, AD102, AD103, AD104, AD106, AD107, GB100, GB102, GB110, GB112, GR100 | 17 |
| 1,240 | GB202, GB203, GB205, GB206, GB207 | 5 |
| DRAM metric unavailable | GA10B, GB10B, GB20B, GB20C | 4 |

NVIDIA [excludes Turing and GA100](https://docs.nvidia.com/cupti/13.4.0/api/structCUpti__PmSampling__SetConfig__Params.html) from the GPU time interval trigger used here at 100 ms. That leaves 21 names for further investigation. Only the original GA102 board has passed direct sampling qualification.

On the RTX 3080 Ti, `--compare-config` read the 9,232-byte device counter availability image with permission. The resulting schedule and the schedule built from the GA102 name alone matched **all 1,896 bytes**. Both MSVC Debug and Release reproduced the catalog and the device comparison. Ordinary access failed at the availability read with CUPTI error 35. Neither comparison starts sampling. A separate Release regression run of `--metrics` and `--sample 0` confirmed one pass and 60/60 completed samples with zero resets.

### Reproduce the schedule comparison

Use the [standalone SDK setup](windows.md#permission-to-read-nvidia-performance-counters) with the matching CUDA CRT headers. Run the final command with performance counter access. It checks every visible CUDA device and fails on a mismatch or unavailable data. The desktop has no dependency on this diagnostic or CUPTI.

```powershell
cmake --build --preset windows-msvc-headless-release --target procglass_windows_pm_support
.\build\windows-msvc-headless\Release\procglass_windows_pm_support.exe --catalog
.\build\windows-msvc-headless\Release\procglass_windows_pm_support.exe --compare-config
```

## What the Windows program contains

0.18.8 · [Offline analysis](../../tools/windowsPmTopology.py) of the digest-pinned program. The UUID appears as a separate declaration. The PCI location and video BIOS are checked in [driver code](../../src/collect/windows/NvidiaDirectDriver.hpp). These checks describe what was qualified. Removing them would provide no evidence that the program fits another card.

Grouping offsets into 512-byte blocks while preserving the original order within each block yielded the following observations.

| Blocks | Operations per block | Settings | Observation |
| ---: | ---: | ---: | --- |
| 80 | 34 | 2,720 | One SM pattern after accounting for the unit ID |
| 12 | 34 | 408 | One DRAM pattern after accounting for the unit ID |
| 139 | 6 | 834 | One identical pattern of local offsets, values and masks. Its function is unresolved. |
| Other | Varies | 122 | No generalization inferred |

For all 92 measured units, the low byte of one value in the block agreed with the low byte of the block index and the packet unit ID. The two sets of IDs matched the SM and DRAM packets independently. Normalizing just that byte left identical ordered operations within each class. SM group sizes were 10, 10, 12, 12, 12, 12, 12. The two short groups lacked slots 2 and 8. The memory packets formed six pairs.

This accounts for 3,962 of 4,084 settings on **one** device. It establishes repetition within that program. It does not establish that any individual setting is portable. The analysis does not reproduce the global order, batch boundaries, credit distribution or resource lifecycle. It emits no program data.

## Mapping CUDA SMs to recorded packets

An ordinary CUDA diagnostic observed all 80 logical IDs from 0 to 79 and a reported ID range of 80 in eight launches of 8,192 one-thread blocks. NVIDIA describes [SM IDs](https://docs.nvidia.com/cuda/parallel-thread-execution/index.html#special-registers-smid) as execution locations which can change during scheduling. The logical numbers alone did not reveal the holes in the packet layout.

We then measured two independent ten-second direct sessions on the qualified device. Each used a separate ordinary CUDA worker and a D3D12 clock observer on the same adapter. The driver diagnostic ran with counter access. Both streams contained 101 complete triggers, including the baseline. Each worker used these pulses.

1. For each of seven bits of the CUDA SM ID, run two 300 ms phases. Threads read their current SM ID. Threads with the selected bit value execute 128 iterations of 64 dependent FP32 fused multiply-add instructions. All threads store the ID and result. Launch 640 blocks of 256 threads every 5 ms, synchronizing after each launch.
2. Repeat using the low seven bits of a permutation of the ID. Run A used `37 × ID + 17`. Run B used `53 × ID + 91` and reversed both the bit order and the order of the two bit values. Each run had 28 phases. The check code was independent of the seven identification bits.
3. Score the complete 100 ms GPU interval in the middle of each phase using [calibrated timestamps](windows-nvidia-direct.md#mapping-triggers-to-history). Require 20 complete launches per scored interval, the expected packet set, at least a twofold difference in each comparison, a valid check code and a one-to-one mapping. Compare the mappings from both sessions.

Both runs identified the same 80 SMs. All 40 observed pairs of slots six apart in the same group mapped to consecutive logical SM IDs. For example, CUDA SM 0 appeared at group 2, slot 2, and SM 38 at group 0, slot 3. The smallest selected-to-control ratios were 147.77 and 86.66. This is diagnostic evidence about SM routing. It does not establish a per-process attribution method or the physical routing of DRAM.

### Replay

The [recorded inputs](windows-nvidia-topology-0.18.8.zip) include both raw streams, byte acknowledgements, clock pairs and timestamped worker launches. Replay needs only Python 3.10 or later. The optional final command checks the original local profile without compiling it, invoking a driver or printing settings.

```powershell
python -B tools/windowsPmTopology.py
python -B tests/WindowsPmTopologyTest.py
python -B tools/windowsPmTopology.py --profile build/direct-nvidia/ga102-616.64-accepted.inc
```

## Next qualification

* **Separate identity from compatibility.** Bind the selected adapter by its current identifier and resolve its PCI location at discovery. Keep the current board restrictions for live programming until independently validated. NVML reported 10,240 cores, maximum SM and memory clocks of 2,100 and 9,501 MHz and a 384-bit bus under an ordinary token. These reproduce the [reference rates](windows.md#independent-nvidia-counter-calibration) for this board. They cannot establish its active unit IDs.
* **Obtain the active layout before programming.** NVIDIA’s [open Linux driver header](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080gr.h) describes masks for enabled graphics clusters and the texture processing clusters within each. Check how these relate to SM slots, obtain independent partition evidence and establish a supported Windows source. The pulse test can validate a known layout only after collection starts.
* **Change one variable at a time.** Compare an independently generated reference on a second GA102 card with the same driver, then repeat on the original card with a different driver. Compare the full ordered program, batches, resource requirements, exact packet masks, metric scales and trigger times. Only relax a check after confirming the corresponding difference. Require controlled loads, 3,000 intervals, overflow, sleep, cleanup, costs and fallback for each new supported combination. Leave mismatches on ordinary GPU readings.
