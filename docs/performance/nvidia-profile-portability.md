# Which NVIDIA counter settings can ProcGlass reuse?

2026-12-16 · Follow-up to [R-095](../ROADMAP.md#r-095--investigate-direct-windows-nvidia-counters-without-cupti) · Windows 11 Pro x64 build 26200, RTX 3080 Ti (GA102), driver 616.64

**We can [build the standard Windows desktop](#building-ga102-counters-without-the-nvidia-sdk) from repository sources and fixtures without an NVIDIA SDK or captured counter template. All 4,084 settings and 60 batches match the original. The [shared model](#cross-architecture-metric-generation) covers selected fields for 27 chip names. Only GA102 has a live-verified complete program.** Neither a matching product name nor the right number of cores establishes which counter units are present. The [generated desktop](#profiles-for-variable-ga102-layouts) now discovers the target and adapts to other [Ampere layouts](#ampere-desktop-profiles). Historical results below identify the checks in each version. These experiments used the [qualified Windows program](windows-nvidia-direct.md#desktop-build) and did not program an unknown GPU.

## Ampere desktop profiles

0.18.31 · The [target comparison](#from-the-schedule-to-2579-operations) identified a shared GA102 hardware performance monitor for GA104, GA106 and GA107. The C++ assembler uses the same fixed system blocks and two SM sweeps six slots apart, including when a group has fewer active lanes. It skips disabled positions. The [driver implementation ID](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/main/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080mc.h) selects the allowed physical group count and limits for active TPCs and framebuffer groups. The [GA104 diagram](https://www.nvidia.com/content/PDF/nvidia-ampere-ga-102-gpu-architecture-whitepaper-v2.pdf#page=46) and [smaller dies](https://comptoir-hardware.com/articles/cartes-graphiques/45395-test-nvidia-geforce-rtx-3050.html?start=1) inform the bounds. Actual masks, routes, core count, width and clocks come from the selected device. The profile cache includes the chip and entire layout.

[Six synthetic cases](../../tests/WindowsPmAmpereTest.py) compared all C++ operations, request boundaries and credit allocations with an independent Python expansion. The two GA104 cases used 2,608 and 1,970 settings, GA106 used 1,726 and 1,520, and GA107 used 1,196 and 1,014. Tests cover narrower buses, missing groups, sparse TPCs, packet reassembly, encrypted cache reuse and invalid identification. Only the GA102 reference has an independent complete capture. On the other chips the fixed domains, credit policy, transport and returned packet format still need live confirmation. A failed driver request or invalid interval ends profiling and leaves standard readings available.

### Standard Windows packages

0.18.32 · The [standard x64 desktop](../WINDOWS.md) includes the generated backend in the per-user MSI and portable ZIP. That version ran Python during configuration. [Native reference generation](#native-reference-generation) replaced this step in 0.18.33. The desktop uses C++ for discovery, assembly, validation and encrypted caching. It needs no Python or NVIDIA SDK at runtime. Private input paths, CUPTI and simulated Ada replay are excluded. Both toolchains [resolve the WDDM functions](../../src/collect/windows/DirectKmt.hpp) from the system copy of GDI32. This avoids LLVM-MinGW imports through DXGI that prevented startup on the test machine. Missing functions leave ordinary recording available.

Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64. The MSVC Release package passed 12 focused CTests, the LLVM-MinGW Clang Release package passed 13 including static runtime checks, and Clang Debug passed eight. Coverage included discovery, lease cleanup, generated programs, preferences, timeline and replay. The MSVC package script verified checksums, MSI metadata, notices, runtime imports and archived CPU/replay/layout commands. Extracting the MSI and ZIP independently produced the same executable SHA-256, `3cca4d57444d6e592d1f19ed101218fa750f9e828351bae99f9df14b7884a65f`.

* With an ordinary token, `--check-nvidia` in the ZIP reported one compatible layout. The driver rejected profiler creation with `ffffffcb`. The archived `--sample-nvidia` returned 2 and reported standard readings. The separate fallback probe continued for 46 process scans, with no counter rows.
* With counter permission, the extracted MSVC executable and the Clang package executable each published a complete execution and DRAM interval at 100 ms. The MSVC profile probe started two independent recorders on the named adapter, confirmed the encrypted cache and reused it without rewriting. Each session used 80 SMs, 93 packets, 4,084 settings and 60 requests.
* These were short checks. The [earlier five-minute results](#five-minute-continuity-and-delivery) apply to the original board. No additional GPU, driver, installation, sleep trial or CI run was used for this packaging change.

### Counter access diagnostics

0.18.34 · Windows 11 Pro x64 build 26200, RTX 3080 Ti, driver 616.64, LLVM-MinGW Clang Release. Under an ordinary account, `--sample-nvidia` found one compatible layout and returned 2 with **NVIDIA denied counter access**. The [driver probe](windows-nvidia-direct.md#direct-lease-experiment) reproduced `ffffffcb` at profiler creation with a successful Windows call and no reservations. The recorder fallback check completed 46 process scans, retained zero counter intervals and cleared the issue on disable.

The [Windows guide](../WINDOWS.md) covers permission options. Settings calls the generator **Automatic profile** even before a sample is available. The driver test replays the separate busy response from the SM reservation (`ffffffed`, RM `63` hex). A failed Windows call, a different command or an unknown status leaves the cause unspecified. This check did not require a second live profiler or a permission change.

### Session-only sampler

0.18.35 · On the same Windows 11 Pro x64 build 26200, RTX 3080 Ti and driver 616.64, the Clang Release desktop’s ordinary sample command returned 2 with access denied. With `--sample-nvidia-elevated`, the ordinary parent requested UAC and received a complete 100 ms interval from the [temporary sampler](../architecture/0007-windows-nvidia-sessions.md#session-only-elevation). Execution was 0.104013% and DRAM bandwidth was 1.20738%. The command returned 0 and no ProcGlass process remained at the half-second check. This was a single-interval access and transport check. The earlier five-minute and power results cover in-process capture.

The two-process test uses a synthetic source and ordinary tokens. It checks clock alignment after delayed launch, interval validation, simulated cancellation, a disconnected reader and child exit. A separate denied-access recorder check retained zero device intervals during 46 process scans. No driver policy changes, service installation or sleep cycle.

### On-demand scheduled sampler

0.18.39 · Windows 11 Pro x64 build 26200, RTX 3080 Ti, NVIDIA 616.64. Installed the MSVC Release MSI under 64-bit Program Files. The ordinary desktop reported an unregistered task. After one approved registration, Task Scheduler showed a single argument-free action with the interactive account, highest run level and zero triggers. The account had read and execute access. Only SYSTEM and administrators had full control.

Two independent ordinary invocations of `--sample-nvidia-scheduled` used the [scheduled sampler](../architecture/0007-windows-nvidia-sessions.md#on-demand-scheduled-sampler) without further prompts. Each returned 0 after a complete 100 ms interval. Execution and DRAM bandwidth were 0.222435% and 1.13765% on the first launch, 0.132026% and 0.656366% on the second. Both task results were 0 and the sampler had exited at each 400 ms check. Removing the test MSI removed the task. After a fresh installation, the explicit registration and removal commands also returned 0 and the task was absent. An existing development desktop kept running throughout.

These are short checks of access, interval delivery and teardown. They do not measure sustained coverage, resource costs, startup at sign-in or recovery from sleep.

## Linux Ampere desktop profiles

0.18.45 · The [Linux x86-64 collector](../../src/collect/linux/NvidiaSession.cpp) builds an in-memory program at each session start. It uses the [same generator as Windows](../architecture/0008-ampere-counters.md) for GA102, GA104, GA106 and GA107. The Linux backend has no disk cache. [Build and native checks](../BUILDING.md#linux-nvidia-performance-counters)

The full PCI address selects one entry in the driver’s card table. Its device minor selects the file to open and its GPU ID resolves the RM device and subdevice instances. NVML must agree on the minor, Ampere architecture, enabled core count and bus width. The live UUID and video BIOS must agree with procfs. The driver supplies the active masks and SM mapping. Unsupported or inconsistent replies stop discovery before counter reservation. Each session requires existing profiling access and checks the allocated stream channel, address and total credits.

For each complete 100 ms interval, the execution denominator is core count times maximum SM clock in Hz times 0.1 s. The bandwidth denominator is bus width in bytes times twice the maximum memory clock in Hz times 0.1 s. Each active SM and DRAM partition supplies one packet, with one timestamp per trigger. A complete trigger on the RTX 3080 Ti has 93 packets. The recorder consumes up to 20 unread triggers and releases the session on overrun or persistent failure.

The 64 KiB Linux ring needs circular mode. In a direct trial without Windows-style acknowledgements, the unmodified Windows program stopped after 21 intervals. Setting the Linux circular bit on the same program delivered 34/34 intervals twice across wrap. The offline checks verify that this is the only setting difference and that all request boundaries and credit allocations agree.

### Linux verification

2026-12-21 · Arch Linux x86-64, RTX 3080 Ti, NVIDIA 620.85.02. The Release collector discovered 80 SMs and 12 memory partitions. NVML reported 10,240 cores, a 384-bit bus and maximum SM and memory clocks of 2,100 and 9,501 MHz. These reproduce the original denominators of 21.504 trillion thread instructions per second and 912.096 GB/s.

The generated program delivered 3,000 consecutive 100 ms intervals after the initial boundary, then 34/34 after reopening. The live test counted zero C++ allocations during reads and rejected a second reservation. The five-minute run included 240 arithmetic bursts and a three-second streaming kernel. Execution peaked at 34.656% and DRAM bandwidth at 87.826%. The streaming worker reported 794.425 GB/s of requested traffic. This exercises the two signals without isolating the worker from other GPU activity.

A separate recorder started during the reservation retained 1,571 ms each of ordinary GPU busy and VRAM history and no execution intervals. With direct counters compiled out, the same check retained 1,596 ms of each. A local compile-time comparison of the Linux RM declarations against the installed 620.85.02 headers passed 176 size, offset and constant checks. Other physical chips, driver versions, multi-GPU operation and sleep recovery remain unverified.

## What Linux already solved

The original 0.15.9 [Linux session](../ROADMAP.md#r-012--establish-which-allocation-dram-and-gpu-tracks-are-defensible) obtained profiling resources through the installed driver without an SDK. Its build pinned a local program by digest. Startup required a single matching device at the expected PCI location, GPU UUID, video BIOS, firmware and driver 620.85.02. On that board the old program included a reference packet in addition to the 80 SMs, 12 memory partitions and timestamp. It used two of the 256 credits for the extra source. The [shared parser](../../src/collect/Ga102Packets.hpp) still supports those historical recordings.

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

## Offline translation of counter schedules

0.18.17 · Windows 11 x64 build 26200, MSVC headless Release, CUPTI 13.4.58. **The host schedule supplies part of the metric program. A new chip still needs an independent driver capture.** The [comparison tool](../../tools/windowsPmSchedule.py) runs the [SDK diagnostic](../../tools/windowsPmSupport.cpp) in host-only mode. It never requests device access, starts sampling or produces a loadable profile. The desktop and its compatibility checks are unchanged.

### Which chips share a schedule?

The diagnostic sent 110 images through a local pipe. For each of the 27 supported pairs it produced the combined schedule, the reversed pair and the two individual metrics. GA102 also supplied separate DRAM read and write controls. Reversing the pair preserved every byte on all 27 chips. For grouping only, the tool clears the five name bytes and the four-byte numeric field that varies by chip. The 27 distinct full images form **seven groups** after this change. Each individual metric has six groups.

| Chips with identical normalized pair | Bytes | Complete metric records differing from GA102 (of 2) | SM values differing (of 17) | DRAM values differing (of 17) |
| --- | ---: | ---: | ---: | ---: |
| GA102, GA103, GA104, GA106, GA107, AD102, AD103, AD104, AD106, AD107 | 1,896 | 0 | 0 | 0 |
| GA100 | 1,896 | 0 | 1 | 0 |
| GH100 | 1,896 | 2 | 0 | 0 |
| GB100, GB102, GB110, GB112 | 1,896 | 2 | 1 | 0 |
| GR100 | 1,896 | 2 | 1 | 0 |
| TU102, TU104, TU106, TU116, TU117 | 2,072 | Different DRAM layout | — | — |
| GB202, GB203, GB205, GB206, GB207 | 1,240 | Separate execution section | — | — |

The images have a `LOPC` identifier and follow the [FlatBuffers table and vector conventions](https://flatbuffers.dev/internals/). Field meanings here are inferences from this SDK version. For the 17 images with the GA102 structure, the individual metrics reproduced the respective fields of the combined schedule. The execution metric accounts for domain IDs 4 and 25 with identical candidate values, and DRAM accounts for ID 30. The TU102 group uses ID 5 for DRAM. The GB202 group uses a separate section tagged 7/7 for execution alongside the 1/2 section for DRAM, still in one SDK pass. This earlier comparison skipped both alternate layouts. The [cross-architecture check](#cross-architecture-metric-generation) now handles their vector fields.

### What survived the driver comparison?

The private check uses the [original GA102 program](windows-nvidia-direct.md#desktop-build) on driver 616.64 as a reference. It extracts the existing template, replaces the following fields from the host image and [rebuilds the program](../../tools/windowsPmProgram.py) using the saved board layout and replayed packet IDs.

* Two 24-byte records contain the exact address, value and mask of the first two operations before the per-unit metric sweep. The driver also writes a third operation at the next word after the second. Its origin remains unexplained, so the template supplies it.
* Within each 28-operation metric block, the first selector, six pairs of control values and four packed event values match positions 0 and 6 through 21 (zero-based). This gives 17 candidate values per unit, **four nonzero on each SM and seven on each memory source**. Only 404 of the 1,564 replaced values are nonzero. The zero matches cannot establish unused field ordering. The event bit positions are a hypothesis for these metrics.
* The read-only and write-only DRAM selectors form the low two bytes of the combined selector in that order. As a negative control, substituting only the read selector changed one operation per memory source, exactly 12 operations. All 80 SMs were unchanged. This checked the reconstruction offline.

With the combined selector the result matched **4,084/4,084 settings and 60/60 batches**. The private template still supplies per-unit addresses and masks, the other 11 values in each block, fixed operations and board identity. The existing generator supplies the traversal order and batch boundaries. No new board, driver, packet format, permission, timing or rate calibration was qualified. A second capture on a GA10x or AD10x chip with the same normalized schedule would isolate changes in the driver program from changes in these metric fields. GH100 shows why matching per-unit values alone is insufficient.

### Reproduce the offline check

Use the [standalone SDK setup](windows.md#permission-to-read-nvidia-performance-counters) and matching CRT headers. The first Python command needs only the local SDK diagnostic. The second optionally compares the pinned private capture. Keep that file local. The analyzer prints counts and chip names, and discards the images on exit.

```powershell
cmake --build --preset windows-msvc-headless-release --target procglass_windows_pm_support
$probe = '.\build\windows-msvc-headless\Release\procglass_windows_pm_support.exe'
python -B tools/windowsPmSchedule.py $probe
python -B tools/windowsPmSchedule.py $probe --profile .\build\direct-nvidia\ga102-616.64-accepted.inc
```

[Five synthetic checks](../../tests/WindowsPmScheduleTest.py) passed, covering identity masking, malformed offsets and lengths, missing or duplicate controls, event fields and replacement of absent template values. The Windows MSVC headless Release lease and layout CTests passed with fake transports. No live profiling, CI or sleep runs were performed.

## Inside the Windows NVPerf target

0.18.18 · Windows 11 x64 build 26200, CUPTI 13.4.58 and driver 616.64. **We reproduced the entire GA102 metric phase without reading a private profile.** The [offline analyzer](../../tools/windowsPmSchedule.py) used the two-metric host image, [target tables and instruction operands](../../tools/windowsPmTarget.py) from the matching `nvperf_host.dll`, the [recorded topology](windows-nvidia-layout-0.18.10.json) and the reference session assumptions below. All 2,579 operations matched the digest of the original metric phase. At this stage the other 1,505 settings still came from the existing template and generator.

### How the target is selected

The [CUPTI diagnostic](../../tools/windowsPmSupport.cpp) supplies its configuration image to [PM sampling](https://docs.nvidia.com/cupti/13.4.0/api/group__CUPTI__PM__SAMPLING__API.html). The same SDK DLL that exposes host scheduling also contains chip-specific hardware performance monitor (HWPM) implementations. We followed the chip-code switch at relative virtual address (RVA) `0x33af70`, the constructor switch at `0x1db810` and the selected object's C++ runtime type information. The analyzer uses the numeric identity from each host image as input to those switches. The live driver also has device identity and topology information. We did not observe where it sources the switch argument at runtime.

The 27 chip names map to **ten HWPM targets**. Seven normalized schedule groups cannot distinguish them. For example, TU102 and TU104 share the TU102 target, while TU116 and TU117 use TU117. GB100 and GB102 use GB100, while GB110 and GB112 use GB110. These are HWPM selections only. The separate GB20x execution section still needs analysis.

| Observation | GA102, GA103, GA104, GA106, GA107 | AD102, AD103, AD104, AD106, AD107 |
| --- | --- | --- |
| Target class suffix | `ga102` | `ad102` |
| Normalized two-metric image | Identical across both groups | Identical across both groups |
| Domain assignment | SM slots start at 2 and 8, memory at 2 | Same three starting slots |
| First 22 local offsets | Identical tables | Identical tables |
| SM source tag | Reference encoding | Different prefix and group mask |

Nine of the 21 virtual method entries point to different code between these targets. Different addresses alone say little about behavior. The SM tag difference is concrete. Slot 8 at `0x1dca30` on GA102 and `0x1f2440` on AD102 uses different constants for the graphics group. For the same first graphics group and local slot the predicted SM tags differ. The existing GA102 decoder cannot assume the same packet IDs on Ada. This is a static prediction awaiting a capture.

### From the schedule to 2,579 operations

The following RVAs refer to the exact x64 SDK DLL pinned by SHA-256 in the analyzer. The investigation used exports, [x64 unwind ranges](https://learn.microsoft.com/en-us/cpp/build/exception-handling-x64?view=msvc-170), runtime type information and LLVM disassembly. No private function was called.

1. The shared HWPM code at `0x208bd0` dispatches global records and iterates active groups and lanes. The GA102 method in slot 14 branches to `0x1e5ff0`. It appends the DRAM operation, copies its 24 bytes, advances just the address by four bytes and appends the copy. This explains the previously unexplained third operation. The SM operation passes through once.
2. Slot 1 at `0x1e9630` maps domains 4 and 25 to the two SM sweeps and 30 to memory. Slots 2 and 6 supply lane and address calculations. The formulas use a mapped physical group, a 16 KiB group stride and a 512-byte unit stride for these sources. The check uses the original board's saved masks, two SM packet replays and the observed order of the two SM sweeps followed by memory.
3. The converter at `0x1daff0` reads the schedule. Slot 10 calls `0x1eb1e0` to emit the first 25 operations. These include four selector words, two packed selector controls, six pairs of control words and four event words. Inspection corrected the earlier packing hypothesis. Each event has a 12-bit low field, seven unused bits, then fields of six, four and three bits. The final three values in this step come from two constants and a target method. The schedule-only check now compares 22 values per unit.
4. Slot 11 at `0x1e5010` completes each measured block. It uses a target constant, the source tag and a mode-dependent final word. The offline check assumes the zero mode flag and the branch without the optional extra write, consistent with the accepted single-pass capture. Other modes remain unknown.

The check hashes three leading operations plus 28 for each of 80 SMs and 12 memory sources. It starts with an empty metric template and compares little-endian address, value and mask triples with the SHA-256 of settings 1,263 through 3,841 inclusive (zero-based). With the optional private profile, the full comparison matched 4,084 settings and 60 batches. Substituting the read-only DRAM selector changed exactly 12 memory operations. These comparisons test reconstruction on one recorded board. They do not measure counter accuracy on new hardware.

### Where batching happens

The `NVPW_GPU_PeriodicSampler_SetConfig` export at `0x1931e0` transfers control to `0x18e770`. This path creates a `RegOpPusherExec` with capacity for 1,024 entries. The append helper at `0x1ddbd0` stores 24-byte operations and flushes a full buffer. The execution path at `0x32ad50` reaches the DTA target. Its conversion loop at `0x35b3b0` advances the input by 24 bytes and output by 32 bytes. The target at `0x35c950` hands the array to a driver callback.

The second split occurs in `nvcuda64.dll` 32.0.16.1664. The loop at RVA `0x2466bc` limits each request to 124 entries and passes [NVIDIA profiler register operations](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/615.71.09/src/common/sdk/nvidia/inc/ctrl/ctrlb0cc/ctrlb0ccprofiler.h) through WDDM. This accounts for eight requests of 124 followed by 32 at a full NVPerf buffer boundary.

We rechecked the [saved debugger trace](windows-nvidia-direct.md#driver-observations). All 195 register requests had the same three NVPerf return sites and two matching CUDA driver return sites. The availability query accounted for 136, configuration 52, start and stop two each, and teardown three. Excluding the [two previously rejected optional requests](windows-nvidia-direct.md#requirements-and-boundaries) left 57 register requests matching the accepted batch lengths in order. The other three batches are credit markers. The six-frame trace confirms the handoff. The earlier chip-specific calls above it were inferred statically.

### Reproduce the target check

Use the [standalone SDK setup](windows.md#permission-to-read-nvidia-performance-counters) and the probe built above. Pass the path to the same x64 SDK's `nvperf_host.dll`. Python checks its digest before reading any offsets. The probe still uses normal SDK host calls to create schedules. Neither step starts a device session. No profile is written.

```powershell
$probe = '.\build\windows-msvc-headless\Release\procglass_windows_pm_support.exe'
$hostDll = '.\build\qualification-091\cuda_cupti-windows-x86_64-13.4.58-archive\lib\x64\nvperf_host.dll'
python -B tools/windowsPmSchedule.py $probe --nvperf-host $hostDll
```

Expect `metric_operations=2579 digest_match=1`. Optionally add `--profile` with the approved private header for the full program check. Nine [synthetic tests](../../tests/WindowsPmScheduleTest.py) and the two fake-transport CTests passed in the Windows MSVC headless Release environment. No live profiling, CI or sleep runs were performed.

The next independent check is a capture on an AD10x board. Compare the predicted SM tag change, packet layout, device rates and request ordering before considering runtime support. The [full reconstruction](#reconstructing-the-full-ga102-program) below covers the remaining operations on GA102.

## Reconstructing the full GA102 program

0.18.19 · Windows 11 x64 build 26200, CUPTI 13.4.58. **All 4,084 settings and 60 request descriptors matched the accepted program without reading a captured template or profile.** The [offline check](../../tools/windowsPmSchedule.py) starts with the SDK schedule and [inspected target](../../tools/windowsPmTarget.py). The [existing generator](../../tools/windowsPmProgram.py) still supplies phase order, traversal of active units and request boundaries. We used the same saved layout and packet replays as the metric check. The original UUID declaration is outside the numeric program.

| Remaining operations | Count | Evidence in the pinned x64 host library |
| --- | ---: | --- |
| Unit setup and reset | 1,386 | Five setup writes at RVA `0x1e3180` and one reset at `0x20974b` for each of 231 blocks. The switch at `0x1e9630` supplies the fixed system lanes. |
| Group controls | 56 | Four sweeps over one system, six memory and seven graphics groups. The loops at `0x1e76e0` and `0x1e92b0` supply bases and masks. |
| Global configuration | 52 | 49 setup writes, two before unit setup and one before credit installation. These include a two-channel sequence, the unrolled clear and set operations at `0x1eac30` and the trigger at `0x1ea970`. |
| Start, stop and cleanup | 11 | Two start and two stop writes followed by seven cleanup operations. The two channel resets use the same stride as setup. |
| **Total outside the metric phase** | **1,505** | **1,263 before and 242 after the 2,579 metric operations.** |

The conversion at `0x1c3f80` selects 108 MHz for this target. The 100 ms interval converts exactly to 10,800,000 ticks. This check uses the recorded single-pass session's trigger, channel, reset and mode choices. It continues to omit the [two rejected optional requests](windows-nvidia-direct.md#requirements-and-boundaries). The matching result establishes one valid sequence for comparison. Other branches and device-specific choices remain unverified.

### Verification without a template

Run the [target check](#reproduce-the-target-check) with `--nvperf-host` alone. Expect `verified_settings=4084 verified_batches=60 template_used=0`. The program digest covers all little-endian 32-bit address, value and mask triples followed by each 32-bit batch start and length, including the three credit markers. The negative control changed exactly 12 memory settings. A separate run with `--profile` compared every field with the original after reconstruction. Eleven [Python tests](../../tests/WindowsPmScheduleTest.py) and the two MSVC headless Release lease and layout CTests passed.

This removes the captured operations as input. The reconstruction remains specific to these SDK bytes and the reviewed GA102 behavior. The saved topology, replay evidence and reference digests remain independent checks. No live counter requests, new device qualification, CI or sleep runs were performed.

### Building the desktop without a captured template

0.18.20 · The private Windows desktop can use the reconstructed program. Preparation needs the exact x64 CUPTI 13.4.58 host libraries, the SDK diagnostic, Python 3.10 or later and the checked-in reference layout and packet replays. The original board UUID, private profile and extracted template are unnecessary. This recipe verifies the GA102 reference configuration. It does not qualify different hardware or driver versions.

Use an x64 MSVC developer shell with the [desktop prerequisites](windows-nvidia-direct.md#desktop-build). Set `$probe` and `$hostDll` as in the [target check](#reproduce-the-target-check). Keep the generated files and executable private. Choose a new output directory under an existing parent and a separate build directory.

```powershell
python -B tools/windowsPmSchedule.py $probe --nvperf-host $hostDll --desktop-inputs build/ga102-inputs
$inputs = (Resolve-Path build/ga102-inputs).Path
cmake --preset windows-msvc-package -B build/windows-msvc-sdk -DPROCGLASS_WINDOWS_PACKAGE=OFF "-DPROCGLASS_WINDOWS_PM_INPUT_DIR:PATH=$inputs"
cmake --build build/windows-msvc-sdk --config Release --target procglass procglass_windows_pm_profile_test procglass_windows_pm_direct procglass_windows_pm_layout
ctest --test-dir build/windows-msvc-sdk -C Release -R '^windows\.pm-(lease|layout|profile)$' --output-on-failure --no-tests=error
```

Expect `template_used=0` and `verified_desktop_headers=3`. The exporter checks the complete program and all three header digests before creating the directory. It refuses to overwrite an existing directory. The layout and seed match the prior build byte for byte. The reference profile has the same numeric operations and an empty GPU identity. This disables raw capture in the standalone static probe. The desktop still [discovers the actual adapter, validates its layout and binds the cache to that device](#profiles-for-variable-ga102-layouts).

[CMake](../../cmake/WindowsNvidia.cmake) checks the three digests again and compiles from its own copies. It rejects packaging, the CUPTI backend and combinations of private input modes. The desktop needs neither the preparation SDK nor Python at runtime. The [older template build](#generated-desktop-build) remains available.

On Windows 11 x64 build 26200 the MSVC Release desktop linked with both legacy input paths empty. Its import table contained no CUDA, CUPTI, NVPerf or Python DLLs. The three offline CTests above passed, including C++ regeneration and encrypted cache reuse against the reference. All 13 Python tests passed. Separate configure checks rejected each changed header, trailing data, mixed inputs and packaging. We did not run live profiling, CI or sleep tests for this build.

## Building GA102 counters without the NVIDIA SDK

0.18.21 · **The private Windows desktop can build its direct GA102 counters entirely from repository sources and test fixtures.** This includes the offline configuration step. No CUDA Toolkit, CUPTI, NVPerf, SDK diagnostic, captured profile or extracted template is required. The installed NVIDIA driver, NVML and permission to use performance counters are still required for live measurements.

As of 0.18.32, follow the [standard Windows packaging instructions](../PACKAGING.md#build-the-windows-x64-packages). Both the MSVC and LLVM-MinGW desktop presets use this generator by default. To run the focused offline checks after building, use `ctest --preset windows-msvc-package -R '^windows\.pm-' --output-on-failure` or substitute `windows-clang-package`. Neither the raw probe nor its reference program can enable profiling on an unrecognized device.

### Native reference generation

0.18.33 · Standard Windows desktop and package builds work offline with the C++ toolchain and no Python installation. [CMake](../../cmake/WindowsNvidia.cmake) checks the SHA-256 digests of the [seed](../../src/collect/nvidia/ampere/WindowsCounterSeed.inc) and [reference layout](../../src/collect/nvidia/ampere/WindowsCounterLayout.inc) during configuration. At build time a [native tool](../../tools/windowsPmReference.cpp) runs the same assembler as the desktop against that layout. It opens no GPU and emits no board identity. A [digest check](../../cmake/WindowsCounterReference.cmake) verifies all 4,084 settings and 60 request boundaries against the original anonymous export before writing the header. Built-in and private inputs have separate output directories.

To reproduce the two checked-in inputs, run `python -I -B tools/windowsPmGa102.py --desktop-inputs NEW_DIRECTORY` with Python 3.10 or later and `zlib`. The independent model replays both SM pulse recordings and verifies all three outputs. Only `WindowsCounterSeed.inc` and `WindowsCounterLayout.inc` belong in the repository. The Python comparisons run when available. Without Python, CTest exercises the native Ampere and Ada fixtures directly. Only the legacy private template importer still requires Python to configure.

### What replaces the SDK

The [GA102 generator](../../tools/windowsPmGa102.py) implements the fixed pair of predicated thread instructions and DRAM bytes. It packs a single execution selector and separate read and write selectors, constructs the event and source tag fields, and emits the two-channel setup and reset sequence with a 10,800,000-tick trigger. These rules come from the [previous target analysis](#inside-the-windows-nvperf-target). The original SDK tools remain available for independent comparisons.

The [assembler](../../tools/windowsPmProgram.py) expands the rules over the [reference layout](windows-nvidia-layout-0.18.10.json) checked against both [SM pulse replays](windows-nvidia-topology-0.18.8.zip). The metric sweep, full program and three generated headers must match their existing digests. CMake checks the headers again. At runtime the [C++ generator](#native-generation-and-local-cache) still checks the selected adapter, discovers active units and validates cached profiles. The reference omits the original UUID, so the standalone static probe cannot capture with it.

### Verification and limits

On Windows 11 x64 build 26200, the fresh MSVC Release build had all three external input paths and the CUPTI DLL unset. All three staged headers matched the [0.18.20 SDK build](#building-the-desktop-without-a-captured-template) byte for byte. The executable imported no CUDA, CUPTI, NVPerf or Python DLL. All four focused CTests passed. The [15 Python checks](../../tests/WindowsPmScheduleTest.py) include a separate process with an empty `PATH`, only seven first-party scripts and the two fixtures. It produced all three pinned headers without the SDK analyzer or any private build inputs.

In 0.18.21 CMake rejected this option in combination with each older input, the CUPTI backend or packaging. The standard desktop now packages the built-in generator. The previous header directory still configured separately. Only this GA102 metric pair and 100 ms session have been reconstructed. Matching the reference does not qualify another architecture, driver or board. No new live profiling, CI or sleep runs were performed.

## Cross-architecture metric generation

0.18.22 · Windows 11 x64 build 26200. **ProcGlass can generate the selected execution and DRAM schedule fields offline for 27 chip names across ten hardware performance monitor targets. Only GA102 has a verified complete driver program.** The [shared model](../../tools/windowsPmMetrics.py) takes an exact chip name. It has no driver access and cannot export a desktop profile. The [GA102 generator](../../tools/windowsPmGa102.py) uses the common fields with its own register layout, session setup, batching and independent reference checks.

### What matches across chips

We compared the model against [host-only SDK schedules](#reproduce-the-target-check) with the pinned 13.4.58 library. Across the 27 combined images the model matched all 49 routing records, all 22 values in each of 71 domain entries, and 30 additional execution records. Each combined result also agreed with the two individual metric controls. The 27 chip names still form seven distinct sets of modeled fields. The SDK comparison covers selected decoded fields, excluding serialization, padding, other metrics and opaque metadata.

| Target families | What carries over | What changes |
| --- | --- | --- |
| GA10x and AD10x | Identical routes, domains and control words | The graphics source ID has a different prefix and group mask. |
| GA100 and GH100 | Same three domain numbers | GA100 changes the execution selector. GH100 keeps the GA102 selectors but changes both routes. |
| GB100, GB110 and GR100 | Same three domain numbers and common DRAM selector | Execution selection and routing differ from GA102. GR100 has a distinct memory route. |
| TU102 and TU117 | Two execution domains and one memory domain | Memory uses domain 5 between domains 4 and 25, two selector banks and four event slots. |
| GB202 | Domain 30 carries the DRAM controls | Execution moves to section 7/7. Its four-record and two-record vectors match. The nested execution descriptor remains uninterpreted. |

### Why matching selectors cannot select the decoder

The [target check](../../tools/windowsPmTarget.py) reads slot 8 from the pinned SDK target tables. We compared the programmed source IDs for every group and lane representable by the two relevant branches, including synthetic combinations outside the reference board. All 768 GA10x and 1,024 AD10x encodings matched the inspected masks, shifts and prefixes. The memory encodings agree. For graphics, AD10x uses a four-bit group where GA10x uses three.

For example, lane 2 of AD10x group 8 and lane 2 of GA10x group 0 both yield `0x502`. The ID alone cannot distinguish those sources. This is a static prediction about the programmed ID. A live packet can carry additional fields. The [existing decoder](../../src/collect/Ga102Packets.hpp) and [topology checks](../../src/collect/nvidia/Topology.hpp) remain GA102-specific.

For the pinned DLL, the two metric emitters occupy RVAs `0x1eb1e0`–`0x1eb86e` and `0x1f33d0`–`0x1f3a5e` (exclusive ends). Each disassembles to 450 instructions, with equal first 22 local offsets in the referenced tables. Static inspection also found the Ada DRAM mirror in the record handler at `0x1f2530`. These observations make AD10x the next candidate for a driver comparison. They leave the full session, packet membership, clock interval, counter scaling and recovery unverified. Before enabling it, compare an independent driver trace with the generated operations and check actual packets and rates under controlled execution and memory workloads on that chip.

### Reproduce the comparison

Run `python -I -B tools/windowsPmMetrics.py` without any SDK. The check hashes the sorted chip-to-target mapping and modeled integer fields against the recorded SDK digest. Expect `verified_chips=27 hwpm_targets=10`. For a fresh independent comparison, run the [optional SDK target check](#reproduce-the-target-check). Expect `metric_model_chips=27 sdk_match=1` and `source_tag_encodings_checked=1792`.

The [private MSVC Release build](#building-ga102-counters-without-the-nvidia-sdk) still matched all 4,084 GA102 settings, 60 batches and three header digests. Four CTests passed, including [19 Python checks](../../tests/WindowsPmScheduleTest.py) for the catalog, malformed records, source collisions and isolated generation. No new chip was enabled. No live profiling, CI or sleep runs were performed.

## Ada counter program comparison

0.18.23 · Windows 11 x64 build 26200. **The [offline model](../../tools/windowsPmAda.py) expands Ada settings and request boundaries without an SDK. Live Ada support remains unverified.** AD102, AD103, AD104, AD106 and AD107 selected the same hardware target in the pinned 13.4.58 host library. For each, the model's unit, group, metric, timing and session inputs matched the [static target reconstruction](../../tools/windowsPmTarget.py) under the session assumptions below. Neither comparison involves a program captured from an Ada driver.

### Which operations change

* The second dispatch at RVA `0x1db9f0` selects the periodic constructors at `0x1ea4a0` and `0x1f3060`. They share 30 of 33 callback addresses, including the main configuration and reset paths. Two differences encode and decode source IDs. The third is a group-control wrapper that still calls `0x1e92b0` and also clears a field in the local output state. The clock conversion at `0x1c3f80` selects 108 MHz for both families, giving 10,800,000 ticks for the proposed 100 ms period.
* The Ada domain switch at `0x1f2070` assigns three lanes to system domain 10, omits domain 11 and moves the remaining single-lane system domains up by one. The writer at `0x2087a0` stores the lane count used by the setup loop at `0x1e3180`. This yields 12 system blocks instead of 11. At equal active masks it adds five setup operations and one reset. The final three system blocks still follow the later memory sweeps.
* The two SM sweeps keep lane starts 2 and 8. The [wider source ID](#why-matching-selectors-cannot-select-the-decoder) preserves group 8 and above. Sparse tests check that group 0 and group 8 stay distinct. The address, value and mask comparison includes both mirrored memory routes.

### Size and evidence limits

Run `python -I -B tools/windowsPmAda.py` for two synthetic cases. The script prints counts and a digest over numeric settings and batch boundaries. It never writes a profile. For an independent check of the target inputs, run the [SDK target comparison](#reproduce-the-target-check) and expect `ada_targets=5 matching_seeds=1 live_verified=0`.

| Input to the offline model | Settings | Requests including credit markers | Assumed packets per trigger |
| --- | ---: | ---: | ---: |
| Ada with the reference board's 80 SM and 12 memory masks | 4,090 | 60 | 93 |
| Full AD102 geometry with 144 SMs and 12 memory sources | 6,598 | 81 | 157 |
| Current GA102 desktop capacity | 4,232 | 64 | 97 |

The second case uses [NVIDIA's full AD102 geometry](https://images.nvidia.com/aem-dam/Solutions/geforce/ada/nvidia-ada-gpu-architecture.pdf#page=7). Both cases assume six memory groups with two sources each, one timestamp, the accepted GA102 two-channel mode, the same exclusions, traversal order and batch splitting. The three markers stand in for credit changes. Actual credit allocations, driver requests, returned packet format, cadence and calibration need independent Ada measurements. The [native profile](../../src/collect/windows/NvidiaDirectDriver.hpp) and [decoder](../../src/collect/windows/NvidiaDirectRecords.hpp) retain their GA102 bounds and the desktop rejects Ada.

Four MSVC Release CTests passed, including 22 Python checks. The GA102 reference still matched all 4,084 settings, 60 requests and the original header digests. Only an RTX 3080 Ti was installed. No live profiling, CI or sleep runs were performed.

### Read an Ada layout without sampling

0.18.24 · The [layout probe](../../tools/windowsPmLayout.cpp) has a separate `--read-ada` mode. It asks the selected local adapter for its chip ID, graphics and memory masks and logical SM routes. It creates no CUDA context, reserves no profiler and submits no counter program. The [desktop compatibility check](../../src/collect/nvidia/Topology.hpp) remains GA102-only. The probe recognizes the [NVIDIA architecture and implementation IDs](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/615.71.09/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080mc.h) for AD102, AD103, AD104, AD106 and AD107.

Build the standalone probe in an x64 MSVC developer shell with the Windows SDK. Only the probe executable is needed on the machine with the card. From a repository checkout the result can also be piped straight into the offline model.

```powershell
cmake --preset windows-msvc-headless
cmake --build --preset windows-msvc-headless-release --target procglass_windows_pm_layout
$probe = '.\build\windows-msvc-headless\Release\procglass_windows_pm_layout.exe'
& $probe --list
& $probe --read-ada | python -I -B tools/windowsPmAda.py --layout -
```

If several adapters qualify, supply the DXGI index after `--read-ada`. In `--list`, `layout` refers to the original GA102 check. On a separate PC, run `procglass_windows_pm_layout.exe --read-ada` and save its single JSON line as UTF-8. Use `python -I -B tools/windowsPmAda.py --layout ada.json` on the analysis machine. Preserve the probe's `--list` result separately for the driver version. The JSON contains the chip name and topology, with no board UUID.

The model accepts at most 4,096 bytes. It checks up to 12 graphics groups with six TPCs each, two SMs per TPC, and six memory groups with one controller mask and up to two subpartitions each. It rejects invalid masks, missing groups, duplicate routes and unpaired SMs. The model expands physical slots from the masks. Logical routes are checked for consistency, but their association with measured packets still needs an independent pulse replay. A successful read reports `live_verified=0` and cannot enable sampling.

On Windows 11 x64 build 26200 the MSVC Release diagnostic rejected the installed RTX 3080 Ti in Ada mode. Its ordinary read matched every saved GA102 mask and route. Full, sparse and smaller simulated layouts passed, and the 144-SM JSON example reproduced the 6,598-setting estimate. Four focused CTests passed, including 23 Python checks. Ada hardware responses, profiling and recovery remain untested.

### Native Ada checks without a GPU

0.18.25 · The [desktop assembler](../../src/collect/nvidia/Assembler.hpp) now also runs against a [test-only Ada model](../../tests/WindowsPmAdaTest.cpp). The two builds share the order of the setup, metric and reset operations, the request splitter and the credit allocator. The test substitutes the proposed system lanes and SM tag prefix, with separate storage for 12 graphics groups, 6,598 settings and 81 batches. Its output type cannot be passed to the live GA102 driver API. The test executable imports only `bcrypt.dll` and `KERNEL32.dll` in the tested MSVC Release build.

The [Python comparison](../../tests/WindowsPmAdaTest.py) supplies ten synthetic layouts. They include the full AD102 case, the reference board's footprint, sparse groups across the group 7/8 boundary, the highest physical slots and populations on both sides of 124-entry request and 1,024-entry page boundaries. For every case, the C++ and Python implementations agreed on the SHA-256 of all ordered settings and batch descriptors, the positions of credit installation and start, and the per-group allocation of the 256-credit budget. The credit check exercises the existing GA102 policy as a hypothesis. The actual Ada driver policy remains unknown.

The C++ test reversed the logical route order and rejected changes to the last setting, a credit marker and a graphics credit count. In the full case, reducing either storage limit by one caused generation to fail. The full numeric program alone needs 6,598 × 12 + 81 × 8 = 79,824 bytes, before credit arrays, metadata or encryption. It cannot fit in the [current 64 KiB cache](../../src/collect/windows/NvidiaDirectProfile.cpp). Any future Ada cache needs its own validated representation and size bound. The GA102 cache and desktop eligibility checks are unchanged.

Use the [private GA102 build configuration](#building-ga102-counters-without-the-nvidia-sdk) with testing enabled. This check needs neither an NVIDIA SDK nor a GPU.

```powershell
cmake --build build/windows-msvc-ga102 --config Release --target procglass_windows_pm_ada_test
ctest --test-dir build/windows-msvc-ga102 -C Release -R '^windows\.pm-ada$' --output-on-failure --no-tests=error
```

All five focused MSVC Release CTests passed on Windows 11 x64 build 26200. No live profiling, CI or sleep runs were performed. Independent Ada evidence is still required for actual requests, credit behavior, packet membership, 100 ms timing and counter accuracy.

### Offline Ada cache validation

0.18.26 · The [Ada model](../../src/collect/windows/NvidiaAdaProfile.hpp) uses one versioned, fixed-size image under an 80 KiB limit. It includes a simulated board and driver key, chip identity, every physical mask and ordered SM route, settings, requests and credits. A caller supplies scratch space for one candidate. A lookup checks the exact length and key before regenerating the program against the expected topology. The validator checks request boundaries, the three credit markers, the 256-credit total, the distribution, all operations and unused storage. It never uses a cached request to index a setting. The image stays in memory. There is no Ada file in the user's profile.

All five focused MSVC Release CTests passed on Windows 11 x64 build 26200. The [native test](../../tests/WindowsPmAdaTest.cpp) round-tripped the ten layouts under each of five synthetic chip identities. It rejected truncation, trailing bytes, bad headers, stale keys and routes, corrupted operations and requests, an excessive count and redistributed credits with the original total. These are storage tests. A chip label on a synthetic topology says nothing about the possible configurations of that chip. The GA102 desktop retains its original 64 KiB encrypted file limit.

### Synthetic Ada packet replay

0.18.27 · The [fixture](../../src/collect/windows/NvidiaAdaRecords.hpp) reads source IDs from the assembled settings and independently derives expected masks from the physical layout. It uses a ProcGlass-only `SIM1` header, full program IDs, a sequence number and two 32-bit words. Source zero carries a timestamp. Each enabled SM and memory partition contributes one packet. The 128-count units, reference rates and one credit per data packet per trigger are simulation inputs. We have no Ada wire recording or measurements of its credit consumption.

The [stream reader](../../src/collect/windows/NvidiaDirectRecords.hpp) shares clock calibration, partial record assembly and interval checks with GA102. The GA102 packet parser and 97-packet limit are unchanged. Replay allows 157 synthetic packets per trigger, four triggers' worth of input per drain and four output rows. Overflow, loss, clock or format errors invalidate the whole drain and end replay until a fresh session starts. An unfinished packet at end of input leaves the stream incomplete.

Windows 11 x64 build 26200, MSVC Release. Four focused CTests passed for hardware counters, profiles, GA102 and Ada. The [Ada test](../../tests/WindowsPmAdaTest.cpp) checked all ten populations. A full synthetic layout delivered 3,000 consecutive simulated 100 ms intervals after a boundary trigger, with alternating 20% and 80% execution, complementary bandwidth, varying packet order and split reads. The fixture and decoder made zero counted C++ allocations in this loop. Negative cases included a high group alias, missing and duplicate sources, sequence loss, an incorrect edge, a stalled clock stream, oversized input, credit exhaustion, overflow and a discontinuity in simulated awake time. This test runs in memory and makes no measurement of driver performance, accuracy or delivery latency.

### Simulated Ada desktop

0.18.28 · Use the [MSVC prerequisites](#building-ga102-counters-without-the-nvidia-sdk). The optional replay build uses the same offline seed generator. The flag defaults to off and the build excludes packaging. The simulated session needs a Vulkan display and no NVIDIA profiler access.

```powershell
cmake --preset windows-msvc-package -B build/windows-ada -DPROCGLASS_WINDOWS_PACKAGE=OFF -DPROCGLASS_WINDOWS_PM_GA102=ON -DPROCGLASS_WINDOWS_PM_ADA_REPLAY=ON
cmake --build build/windows-ada --config Release --target procglass procglass_windows_ada_replay_test procglass_windows_scrub_probe
ctest --test-dir build/windows-ada -C Release -R '^windows\.pm-ada-replay$' --output-on-failure --no-tests=error
.\build\windows-ada\Release\procglass_windows_scrub_probe.exe ada-smoke
.\build\windows-ada\Release\procglass.exe --ada-replay
```

[Replay](../../src/collect/windows/AdaReplay.cpp) opens a separate desktop session with the simulated AD102 selected. It generates a full candidate in memory. It uses no live recorder, saved settings, profile file or first-run prompt. The title, GPU selector, tray tooltips and Settings identify the simulation. **Simulate Ada counters** switches the replay between the synthetic packet stream and the independent replay busy gauge. The other GPU keeps its standard readings. No per-process SM or DRAM measurements are supplied for the simulated AD102.

A 20-second cycle includes a 97% execution peak over 2.9–3.0 s and an 86% bandwidth phase. At 12 s the replay injects overflow. Busy time remains available. The next valid boundary arrives at 14 s and the first recovered interval ends at 14.1 s. The missing 2.1 s stay uncovered. A late wake that misses a trigger also needs a new boundary. The 100 ms stream has its own timer, independent of the hardware graph interval.

Windows 11 x64 build 26200, MSVC Release. The [desktop replay test](../../tests/WindowsAdaReplayTest.cpp) and tray session CTest passed. At both 100 ms and 500 ms hardware refresh, the peak and range mean matched, the 11–15 s selection covered 1.9 s of bandwidth, and the original snapshot stayed intact. The warmed source made zero counted C++ allocations during the test, including recovery. The [private desktop check](../../tools/windowsScrubProbe.cpp) exercised Vulkan and native tray events using a simulated shell. The final run hid and reopened the window, retained the pin at 4.849 s with 64% execution, 12% bandwidth and 12% busy time, verified the labeled tray tooltip and found no execution value at 12.5 s.

**Live Ada remains disabled.** Next compare the generated program with an independent trace from the same chip and masks, including actual request order, credit grants, overflow reporting, raw packet identifiers and trigger clocks. Qualify the scale and 100 ms response under separate execution and memory workloads before connecting an Ada decoder to a live session. Synthetic replay cannot resolve these questions.

### Logical and physical graphics groups

0.18.29 · The [RTX 4070 probe](https://github.com/reindertpelsma/kayfabe/blob/921c39444faede8c36e69eef50f8aa5103328378/traces/real_ad104/README.md) records four logical graphics processing clusters (GPCs) mapped to physical groups 0, 2, 3 and 4. Directly indexing physical masks by the logical SM group would reject all routes through logical group 1. NVIDIA's [mapping control](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/580.159.04/src/nvidia/src/kernel/gpu/gr/kernel_graphics.c#L2843-L2848) copies the logical GPC and local TPC ordinal from global SM order.

[Discovery](../../src/collect/nvidia/Topology.hpp) requests [CHIPLET_GPC_MAP](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/615.71.09/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080grmgr.h#L74-L85) for every logical group in one read-only call, including on densely populated chips. Each reply must identify the requested group, succeed and select a distinct enabled physical group. A missing or ambiguous map stops discovery. The stored and exported `sm` pairs remain in SM order. Each pair contains the physical GPC ID and the original local TPC ordinal. The assembler still walks enabled physical slots. No profile format changed.

On Windows 11 x64 build 26200 the MSVC Release layout, profile and Ada CTests passed. The [layout probe](../../tools/windowsPmLayout.cpp) exercised a dense permutation, holes, malformed replies, invalid logical indices and failure without publishing a partial layout. An ordinary-token `--read` on the local RTX 3080 Ti preserved all 80 routes and every field of the [reference layout](windows-nvidia-layout-0.18.10.json). No Windows Ada device was available. A driver that rejects the new map query cannot use generated counters.

### Recorded Ada graphics layouts

0.18.30 · Two independent Linux recordings exercise the [graphics discovery code](../../src/collect/nvidia/Topology.hpp). The [test data](../../tests/WindowsPmAdaTraces.py) contains only masks, ordered SM pairs and the one measured group map. The tests need no downloads. No board identifiers, binary traces or generated profiles are installed.

* **RTX 4070, AD104, driver 580.159.04.** The [read-only control log](https://github.com/reindertpelsma/kayfabe/blob/921c39444faede8c36e69eef50f8aa5103328378/traces/real_ad104/grfs_probe_real_ad104_4070.txt) supplies physical mask `0x1d`, the TPC masks and all 46 SMs. Its chiplet map sends logical groups 0–3 to physical groups 0, 2, 3 and 4. The first pair moves from logical group 1 to physical group 2. Group 1 has no physical TPCs. The driver reports 23 active TPCs across the other four groups.
* **RTX 4090, AD102, driver 575.51.03.** The [boot trace](https://github.com/reindertpelsma/kayfabe/blob/921c39444faede8c36e69eef50f8aa5103328378/traces/ad102_boot1.bin) supplies physical mask `0xffe`, 64 TPCs and 128 SMs. Its static mask and SM order replies leave the exact chiplet assignment ambiguous within each equal-population group. The test tries ascending physical IDs 1–11 and a second map that swaps the two five-TPC groups and reverses the nine six-TPC groups. The normalized routes differ and the physical program stays identical. Both maps are test inputs. Live discovery always requires the driver's answer.

The [native replay](../../tests/WindowsPmAdaTest.cpp) projects each recorded global SM entry onto the GPC ID and local TPC ordinal that the driver returns for the shorter mapping request. It exercises Windows discovery using a simulated transport. It checks every translated pair, cache validation, program assembly and synthetic packet membership. The [Python test](../../tests/WindowsPmAdaTest.py) checks the exported route convention, ordered settings and request digest, phase boundaries and per-group credits. Direct use of the logical IDs failed the physical slot check on both layouts. The native reader also rejected a fused target, a duplicate, a truncated map and an otherwise complete map with incompatible TPC counts.

| Recorded graphics | Synthetic memory inputs | Settings | Requests with credit markers | Program SHA-256 |
| --- | --- | ---: | ---: | --- |
| RTX 4070 | Three groups with both partitions enabled | 2,352 | 45 | `6b06401c90ee14f03bdbd29b9d9498682d8da420537f58ac43feda3ecd354437` |
| RTX 4090 | Six groups with both partitions enabled | 5,978 | 75 | `8adddde870c5792ee9da1ea4c44ae50aa0a46b2d39c639deae9766997ae6c424` |

The digests identify ProcGlass outputs. Neither recording includes the required memory-partition controls or a periodic profiling session. The comparison establishes agreement between generators using measured graphics inputs. Actual Ada register requests, credits, raw packets, rates and timing still need independent evidence. The [desktop simulation](#simulated-ada-desktop) retains its synthetic full layout. Live Ada counters remain disabled.

The original files matched their pinned SHA-256 digests and every extracted field. To repeat the optional source check, use local copies of the two linked files with their original bytes. For the offline regression use the [private MSVC configuration](#building-ga102-counters-without-the-nvidia-sdk).

```powershell
python -I -B tests/WindowsPmAdaTraces.py ad102_boot1.bin grfs_probe_real_ad104_4070.txt
cmake --build build/windows-msvc-ga102 --config Release --target procglass_windows_pm_ada_test
ctest --test-dir build/windows-msvc-ga102 -C Release -R '^windows\.pm-ada$' --output-on-failure --no-tests=error
```

Windows 11 x64 build 26200, MSVC Release with the optional replay build enabled. The desktop built and all five focused CTests passed for layout, profile, Ada, desktop replay and GA102. No live profiling, CI or sleep runs.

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

This accounts for 3,962 of 4,084 settings on **one** device. It establishes repetition within that program. It does not establish that any individual setting is portable. This initial analysis left the global order and batch boundaries unresolved. The [offline reconstruction](#regenerating-the-windows-configuration-offline) below checks both. Credit distribution and resource management remain separate.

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

## Read-only discovery before sampling

0.18.10 · **The installed Windows driver returned enough information to predict the exact packet set on this board before acquiring counters.** The [diagnostic](../../tools/windowsPmLayout.cpp) opens a temporary WDDM device on the single matching DXGI adapter. It makes 12 fixed GET requests, closes the device and prints a [layout](windows-nvidia-layout-0.18.10.json) only on complete success. It needs no private counter profile, SDK, CUDA context, sampling session or elevation. The desktop does not run the diagnostic.

The request definitions came from NVIDIA’s [graphics controls](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080gr.h), [graphics information indices](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrl0080/ctrl0080gr.h) and [framebuffer controls](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080fb.h). We observed the subdevice selector on a Windows GET request from the earlier SDK diagnostic. The [WDDM transport](../../src/collect/windows/NvidiaDirectDriver.hpp) is private to the tested driver. The open headers give us no Windows compatibility guarantee.

| Driver result | Observed value | Check against the two earlier recordings |
| --- | --- | --- |
| Graphics processing cluster (GPC) mask | `0x7f` | All seven groups present |
| Texture processing cluster (TPC) masks by GPC | `0x3e`, `0x3e`, then five `0x3f` | TPC 0 absent in groups 0 and 1. Both lack slots 2 and 8. |
| SMs per TPC and logical SM routes | Two per enabled TPC, 80 routes | All 80 matched the independently measured CUDA IDs |
| Framebuffer group (FBP) and controller (FBPA) masks | Both `0x3f`, one controller per group | Six groups |
| FBPA subpartition masks | `0x3` in every group | All 12 DRAM packet IDs matched |

For this chip the driver’s SM table lists a GPC and a **zero-based ordinal among enabled TPCs**. Look up that ordinal in the set bits of the GPC’s TPC mask, lowest first. With physical bit position `t`, logical SM number `s` and group `g`, the low byte of its packet ID was `32*g + 2 + t + 6*(s % 2)`. For example, SM 38 returned group 0, ordinal 0. Bit 0 is absent, so the first enabled bit is 1. That correctly predicts slot 3. Treating the ordinal as a physical bit would predict the missing slot 2.

For DRAM the low byte was `32*g + 2 + b` for each enabled subpartition bit `b`. This validates packet membership only. All six groups have both bits set, so this test cannot distinguish a permutation of the memory sources, establish address routing or show how a partially disabled memory group behaves.

In a separate ordinary-token check, the profiler-specific subpartition query returned [NV_ERR_NOT_SUPPORTED](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/nvstatuscodes.h) (`0x56`) for all six entries even though the outer request succeeded. The diagnostic uses the ordinary framebuffer subpartition query and checks every status, index and mask. Reading a layout confers no permission to collect counters.

### Reproduce the layout check

The first command works offline with Python 3.10 or later. For a live comparison use the MSVC x64 developer environment on the tested board and driver. Use a fresh output file and stop on any probe failure.

```powershell
python -B tools/windowsPmTopology.py --layout docs/performance/windows-nvidia-layout-0.18.10.json
cmake --preset windows-msvc-headless
cmake --build --preset windows-msvc-headless-release --target procglass_windows_pm_layout
$layout = .\build\windows-msvc-headless\Release\procglass_windows_pm_layout.exe --read
if ($LASTEXITCODE) { throw 'Layout unavailable' }
$path = Join-Path build ("layout-" + [guid]::NewGuid() + ".json")
$layout | Set-Content -Encoding ascii -LiteralPath $path
python -B tools/windowsPmTopology.py --layout $path
```

MSVC Debug and Release produced the same JSON in 25/25 fresh processes each under a medium-integrity token. Replay used the two 100-interval recordings above. The offline checks reject swapped SM pairs even when every packet ID remains present, a substituted TPC mask with the same population and a missing DRAM subpartition. The CTest fixture injects failure at every request, partial driver replies and invalid mappings without touching a GPU.

## Regenerating the Windows configuration offline

0.18.11 · The [generator](../../tools/windowsPmProgram.py) reproduced the approved 115,056-byte header exactly on the RTX 3080 Ti with driver 616.64. This is a reconstruction from the [discovered topology](windows-nvidia-layout-0.18.10.json) **and a private template**. The layout determines where repeated operations go. The template supplies their meaning, the fixed operations and the original board identity.

The extraction step reads only the approved profile. Its 3,337-byte output holds 132 example or fixed settings, block bases, eleven fixed block IDs and the identity declaration. It contains neither an active SM list nor the batch table. A separate generation process used this template, the layout and the two recorded pulse runs for validation without opening the reference header.

| Phase | Expansion | Settings |
| --- | --- | ---: |
| Shared setup and reset | Five setup operations and one reset for each of 231 blocks | 1,386 |
| Metric selection | 28 operations for each of 80 SMs and 12 DRAM units | 2,576 |
| Group operations | Four sweeps over one system, six memory and seven graphics groups | 56 |
| Fixed operations | Preserve the remaining driver operations in their observed phases | 66 |
| **Total** | | **4,084** |

SMs are visited in two passes, first the lower slot of each enabled pair and then the upper slot. The generator also places one auxiliary block per enabled TPC. The 231 setup blocks and reset blocks use the same order. For the long phases, splitting at 1,024 operations and then at 124 per request reproduced every short batch as well. The three zero-length descriptors mark credit operations. The [driver](../../src/collect/windows/NvidiaDirectDriver.hpp) still owns the credit amounts and session lifecycle outside the header.

### Verification and limits

* The generated file matched the original SHA-256 and every byte, including identity and formatting. A second generation with `--compare` checked every ordered offset, value, mask and batch start and length. An independent MSVC check compiled both headers in separate namespaces, traversed all 60 batches and consumed each of the 4,084 settings once. The three credit markers occurred at zero-based indices 1, 26 and 29.
* CMake accepted the generated profile under its existing digest check. Both original and regenerated headers produced identical staged copies with Windows line endings. The private MSVC headless build passed 28/28 tests in Debug and Release. These checks submitted no live counter commands.
* [Synthetic tests](../../tests/WindowsPmProgramTest.py) moved a TPC into the adjacent hole. Exactly 74 operations moved, covering two 34-operation SM blocks and one six-operation auxiliary block. Only two values changed. Tests also reject reordered operations, a shifted batch boundary, altered fields and unapproved output. The CLI refused a changed layout, an invalid template, an unapproved comparison file and overwriting a file.
* The batch rules and auxiliary block placement reproduce one board. Their portability remains unverified. The tool checks the original profile, template and regenerated bytes against pinned digests. It never writes a different program, changes the current desktop profile or authorizes another device. The [subsequent live test](#live-sampling-with-the-generated-profile) used this regenerated header on the same board.

### Reproduce the offline comparison

Use Python 3.10 or later. Keep the template and generated header private. Both include the board identity and hardware configuration. The following commands create new files in the ignored local build directory. Omit `--compare $ref` to regenerate without reading the full reference after extraction. The output digest check still applies.

```powershell
$ref = 'build/direct-nvidia/ga102-616.64-accepted.inc'
$layout = 'docs/performance/windows-nvidia-layout-0.18.10.json'
$base = Join-Path build/direct-nvidia ([guid]::NewGuid().ToString())
python -B tools/windowsPmProgram.py extract $ref "$base.json"
if ($LASTEXITCODE) { throw 'Template extraction failed' }
python -B tools/windowsPmProgram.py generate "$base.json" $layout "$base.inc" --compare $ref
if ($LASTEXITCODE) { throw 'Profile comparison failed' }
```

Without a private profile, run `python -B tests/WindowsPmProgramTest.py` for the synthetic checks.

## Live sampling with the generated profile

2026-12-16 · 0.18.11 · Windows 11 Pro x64 build 26200, RTX 3080 Ti (GA102), driver 616.64. The private MSVC headless build used the generated header as `PROCGLASS_WINDOWS_PM_PROFILE`. Before sampling we checked its SHA-256, the CMake cache, the staged copy after line-ending conversion and a fresh [layout read](#read-only-discovery-before-sampling). The hardware layout matched the recorded JSON.

An ordinary lease attempt failed at profiler creation and closed the device cleanly. Only the standalone sampler ran elevated. The independent CUDA workload and D3D12 clock observer ran under an ordinary token. No permission policy, installed package or desktop configuration changed. The sampler module snapshots showed NVML and no CUDA, CUPTI or NVPerf DLLs.

### Workload response and reacquisition

Each six-second capture delivered 60 complete triggers. The first is a time boundary, leaving 59 measured intervals. A [calibration worker](../../tools/windowsPmCalibration.py) ran ten cycles of idle, arithmetic, streaming copies and mixed work after warm-up. Release ran before the first five-minute capture. Debug reacquired the profiler after that capture. All 80 commands fit inside their assigned 100 ms intervals. The table gives median deviations from the compiled worker's expected counts after subtracting the median idle counts for that run.

| Workload | Release instructions | Release bytes | Debug instructions | Debug bytes |
| --- | ---: | ---: | ---: | ---: |
| Arithmetic | +0.008% | +2.021% | 0.000% | +0.071% |
| Streaming copy | +0.017% | +0.199% | 0.000% | +0.010% |
| Mixed | +0.004% | +0.179% | 0.000% | +0.011% |

These counters measure the whole device. Individual Debug intervals reached +39.52% for streaming instructions and +58.11% for arithmetic bytes compared with the worker alone. Subtracting median idle activity cannot isolate other work in a particular interval.

### Five-minute continuity and delivery

Both MSVC Release runs produced 3,001 consecutive triggers, including the initial boundary. Each contained 279,093 packets and crossed the 4 MiB ring twice. All 3,000 GPU time differences per run were exactly 100,000,000 ns. The [C++ packet parser](../../src/collect/Ga102Packets.hpp) and [Python decoder](../../tools/windowsPmPackets.py) independently agreed on sequence, timestamps, instruction counts and byte totals for all 6,122 triggers across the four runs. All four samplers reported successful teardown.

The [first capture](windows-nvidia-generated-clock-0.18.11.zip) **failed the delivery clock check**. At trigger 916 (the 915th scored interval), the acknowledgement preceded the interpolated end by 107,467 ns. The preceding D3D12 query took 1.6938 ms, the only one of 10,210 queries over 1 ms. As a diagnostic, interpolating across the two neighboring pairs instead gives a positive 850,457 ns delay. That suggests calibration uncertainty. The original observation and rejection stand. No pair was dropped from the replay and no negative delay was clamped.

The second run used the same settings, binary, clock cadence and checks. All 3,000 delivery checks passed against 10,034 clock pairs. The largest gap between pairs was 51.507 ms. The longest query took 0.3613 ms. The sampler acknowledged 8,930,976 bytes in 3,005 reads, including four split triggers. Time from mapped interval end to the acknowledgement covering its final byte was 8.244 ms at p50, 16.972 ms at p95, 24.743 ms at p99 and 34.640 ms maximum. None exceeded 100 ms.

### Replay and scope

The [capture archive](windows-nvidia-generated-0.18.11.zip) contains both short packet streams, timestamped workload logs, clock pairs, sampler logs and module snapshots. For the second long run it includes the validated per-trigger totals and SHA-256 of the local raw file. Offline replay needs Python 3.10 or later. The long replay checks timing and delivery from those totals. Raw packet membership was checked locally before export.

```powershell
$archive = 'docs/performance/windows-nvidia-generated-0.18.11.zip'
python -B tools/windowsPmPackets.py --direct $archive
python -B tools/windowsPmPackets.py --sustained $archive
```

To reproduce the first run’s expected rejection, pass `windows-nvidia-generated-clock-0.18.11.zip` from the same directory to `--sustained`. The message is `Invalid GPU interval or delivery clock`.

For a live repeat, use the generated `.inc` from the [offline comparison](#reproduce-the-offline-comparison) as the profile in a separate [private build](windows-nvidia-direct.md#run-and-replay). Follow the [stream and clock procedure](windows-nvidia-direct.md#five-minutes-through-the-direct-driver) with fresh filenames. These measurements cover the standalone sampler on the same board and driver. They do not establish portability, desktop rendering latency or process attribution.

## Generated desktop build

For a new build, the [built-in GA102 generator](#building-ga102-counters-without-the-nvidia-sdk) removes the need for an SDK or an extracted template. The following instructions cover the original template option.

0.18.12 · The [private Windows build](../../cmake/WindowsNvidia.cmake) accepts the 3,337-byte template directly. CMake runs the [offline generator](../../tools/windowsPmProgram.py) against the checked-in layout and both recorded SM pulse runs. It verifies separate SHA-256 digests for the resulting configuration and expected layout before compiling them. No GPU or counter access is needed to configure the build. After extraction, the full original profile is no longer a build input.

Use an x64 MSVC developer shell with the [desktop prerequisites](windows-nvidia-direct.md#desktop-build), Python 3.10 or later and the private template from [offline extraction](#reproduce-the-offline-comparison). Set the template path below to the file you extracted. Keep the template, generated headers and executable private.

```powershell
$template = (Resolve-Path build/direct-nvidia/ga102-616.64-template-0.18.11.json).Path
cmake --preset windows-msvc-package -B build/windows-msvc-generated -DPROCGLASS_WINDOWS_PACKAGE=OFF "-DPROCGLASS_WINDOWS_PM_TEMPLATE:FILEPATH=$template"
cmake --build build/windows-msvc-generated --config Release
ctest --test-dir build/windows-msvc-generated -C Release --output-on-failure
.\build\windows-msvc-generated\Release\procglass.exe
```

The package preset supplies the desktop dependencies and static runtime. The explicit override disables packaging. Use a separate build directory from the original profile or CUPTI builds. The generated option cannot be combined with either. No template or Python installation is needed at runtime.

In Settings, select the supported GPU chart and look for **Direct driver · Generated profile**. The build reuses the direct driver's saved **NVIDIA performance counters** switch, off by default. On each new request the [recorder session](../../src/collect/windows/NvidiaDirectSession.cpp) checks the board, driver and selected adapter, then compares a [fresh read-only layout](../../src/collect/nvidia/Topology.hpp) with the compiled one before requesting the profiler. This includes all 80 logical SM routes and every graphics and memory mask. Failure leaves ordinary readings available. No discovery, generation or comparison was added to the 100 ms sample path.

### Desktop verification

On Windows 11 Pro x64 build 26200, RTX 3080 Ti and driver 616.64 the generated MSVC desktop passed all 38 tests in each of Debug and Release. The original profile and CUPTI Release desktops each passed 38/38, ordinary MSVC headless Release 28/28, Windows Clang desktop Debug 36/36 and Release 37/37, and Python 66/66.

* The staged profile matched the [live diagnostic build](#live-sampling-with-the-generated-profile) byte for byte. CMake rejected an unrecognized template, two direct inputs, simultaneous CUPTI and packaging. An unchanged reconfigure left the staged file intact. Changing a disposable copy of the template failed the next build, and restoring it allowed automatic reconfiguration. A staged Desktop install omitted the executable and both private headers.
* The [layout fixture](../../tools/windowsPmLayout.cpp) rejected a different TPC mask with the same population, swapped SM pairs and a missing memory subpartition. Ordinary counter denial and an elevated contender each left the recorder running for 47 scans with zero counter intervals. With permission, the recorder captured 34 then 35 updates across a toggle with no lost session or reader skips.
* The [isolated Vulkan desktop](../../tools/windowsScrubProbe.cpp) exercised real window rendering and simulated tray notifications without changing saved preferences. At 500 ms process cadence it restored execution and bandwidth at the 951 ms pin. Busy time was still in its independent startup gap. At 100 ms process cadence it ran for 310.301 s, hid the timeline and reopened it through the tray. It retained 300,000 ms of CPU coverage. At the restored 21.951 s pin, slot zero showed 0.375% execution, 1.715% DRAM bandwidth and 19% busy with hardware and process history available. Its module snapshot included Vulkan, D3D12 and NVML, with no Python, CUDA, CUPTI or NVPerf DLLs. Sleep recovery for this build and support for other hardware or drivers remain unverified.

## Native generation and local cache

0.18.13 · The template build above also embeds the compact operation patterns, checked by a separate digest. The offline Python output remains the independent reference for validation. The app runs [C++ generation and cache lookup](../../src/collect/windows/NvidiaDirectProfile.cpp) on the profiling thread, only when requested for one selected GPU.

1. Check the original board, driver, UUID, video BIOS and current adapter. Read the actual layout and compare every mask and logical route. A mismatch ends the request before opening the cache or reserving the profiler.
2. Try one encrypted file under the user's local application data. Windows Data Protection binds it to the user with additional input covering the format version, board, PCI location, video BIOS, driver and layout. The 64 KiB file limit covers a 49,488-byte payload and encryption overhead. Compare every setting and batch to the compiled reference.
3. On a miss, expand the fixed operations and live TPC and memory masks into the ordered requests in C++. Require an exact match before acquiring the profiler. The session uses the resulting in-memory profile, including during cleanup.
4. Only after publishing the first complete, validated interval, start a single writer to encrypt and atomically replace the file. The writer shares immutable data with the session and joins after driver teardown. Failure to save leaves collection running. A cache hit needs no writer. Each session still validates the live packets and clock pairs.

The [focused test](../../tests/WindowsPmProfileTest.cpp) in the private MSVC Release build passed generation, all 4,084 settings and 60 requests, encrypted reuse, route mismatch, changed operations and batches, corruption, replacement, truncation and the file size limit. Its opt-in `--live` mode also passed on the original RTX 3080 Ti with driver 616.64. Two short independent recorders delivered readings, the first created a verified temporary cache and the second left its write time unchanged. These checks cover correctness on one device. They do not measure startup performance or qualify another GPU.

## First launch

0.18.14 · On the first live launch of this build, ordinary recording starts before the [desktop](../../src/app/Desktop.cpp) checks the board identity and offers a choice. The identity check does not reserve the profiler, access the cache or submit counter settings. Normal tray launches ask immediately. When Windows requests a hidden or minimized start, the choice waits for the first timeline open so a hidden dialog cannot block tray startup. Replay and isolated desktop probes skip setup.

The [preference test](../../tests/DesktopPreferencesTest.cpp) in MSVC Release passed accept, decline, missing or invalid markers, no answer, reload and later changes. A short local check on the qualified Windows host found that an explicit hidden launch also hid the initial dialog. After deferring that case, the Release desktop produced a visible NVIDIA performance counters dialog alongside the live timeline when launched hidden with `--show-window`. The process was stopped without answering. The saved settings file retained its original hash. The two answers were exercised with injected choices in temporary preferences.

## Adapter discovery and driver changes

0.18.15 · The [generated build](#generated-desktop-build) opens the unique requested DXGI adapter by its current Windows LUID and requires one physical node. It looks up the current PCI address in the system NVML library and verifies the returned UUID against the recorder's selected slot. Other adapters no longer exclude a machine. Select one named GPU chart when multiple GPUs are present.

The [probe](../../src/collect/windows/NvidiaDirectProfile.cpp) checks the NVML architecture and the driver's [read-only architecture control](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/main/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080mc.h) against the [chip implementation](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/main/src/common/inc/swref/published/nv_arch.h). The ordinary-token response on this machine was architecture 0x170, implementation 2, revision 0xa1. That build only accepted GA102. The [current backend](#ampere-desktop-profiles) also uses that target for GA104, GA106 and GA107. The driver version, board IDs, UUID, PCI address, video BIOS, core count, memory width, maximum clocks and layout all participate in cache invalidation. The transient LUID is excluded. The reference rates now use the selected card's [NVML](https://github.com/NVIDIA/go-nvml/blob/main/pkg/nvml/nvml.h) core count times maximum SM frequency and twice the maximum memory frequency times bus width in bytes.

The first increment retained the original layout check. The focused MSVC Release test verified that simulated changes of driver, UUID, board, PCI location, video BIOS and clocks cause fresh generation. The original static profile and raw capture diagnostic keep their exact identity checks. One tested Windows private transport remains available. A different driver must accept its request and reply formats. A successful discovery alone cannot establish compatibility.

## Profiles for variable GA102 layouts

0.18.16 · The private generated desktop now uses the original layout as a regression fixture. It can generate profiles for other GA102 boards and try other driver versions. **Only the original RTX 3080 Ti on 616.64 has live evidence.** The new layouts and driver changes below are synthetic.

### Read-only check on a new machine

The [layout diagnostic](../../tools/windowsPmLayout.cpp) builds with MSVC or LLVM-MinGW. The packaged app also provides `--check-nvidia`. It requires no template, profiling lease, CUDA toolkit or elevation. In a configured MSVC build, run the following commands. Replace the build directory as appropriate and substitute the DXGI index printed by the first command for `0`.

```powershell
cmake --build build/windows-msvc-generated --config Release --target procglass_windows_pm_layout
.\build\windows-msvc-generated\Release\procglass_windows_pm_layout.exe --list
.\build\windows-msvc-generated\Release\procglass_windows_pm_layout.exe --read 0
```

The list includes the device ID, driver version encoded by DXGI, architecture, implementation, layout read status and SM count. `layout=1` means the diagnostic could read a consistent supported Ampere layout. It does not check profiling permission or counter accuracy. The JSON reader accepts an omitted index when exactly one matching layout is present. No UUID or counter settings are printed. The earlier offline Python comparison still expects the original reference.

### How the program changes

* [Discovery](../../src/collect/nvidia/Topology.hpp) uses NVIDIA's [GPC and TPC masks](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/main/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080gr.h) and [framebuffer queries](https://raw.githubusercontent.com/NVIDIA/open-gpu-kernel-modules/main/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080fb.h) to retain physical group IDs, including holes. Each enabled TPC must have two distinct logical SMs paired on the same route. Each enabled memory group must have one controller and one or two active subpartitions. Cross-check NVML core and bus counts at 128 cores per SM and 32 bits per subpartition.
* The [assembler](../../src/collect/windows/NvidiaDirectProfile.cpp) visits active units in the template's phase order. It recalculates request boundaries, start, stop and cleanup indices. The fixed arrays allow 4,232 settings and 64 requests. A separate count check covers the fixed phases, group sweeps, setup and reset blocks, and metric operations. A cache hit must match every operation computed from the trusted template and live masks, plus every batch and credit assignment. The reference layout additionally requires the full original program. The new cache format still fits within 64 KiB.
* The [driver](../../src/collect/windows/NvidiaDirectDriver.hpp) requires at least 256 stream credits. Give active memory groups their proportional whole shares based on packet count. Apportion the rest among graphics groups by SM count using largest remainders. This policy reproduces the measured distribution on the original card. Its behavior on other configurations needs hardware validation.
* The [decoder](../../src/collect/windows/NvidiaDirectRecords.hpp) expects the exact active packet IDs and one time packet per trigger, up to 97 packets. It retains a split record across reads. The existing sequence, 100 ms timing, calibration and range checks still apply. Only a complete interval can activate counters and allow a cache write. At this stage Linux and the original static program retained their fixed packet contracts.

### Focused checks

Windows 11 x64 build 26200, MSVC Release. Four CTests passed for hardware counters, lease cleanup, layout discovery and profiles. The ordinary read-only list identified one GA102 with 80 SMs. The [short live probe](../../tests/WindowsPmProfileTest.cpp) on driver 616.64 published intervals in two independent recorders on the selected named adapter and reused the same temporary encrypted cache. The existing Linux 94-packet test passed using Windows Clang and the stub collector. Native Linux, other GPUs, other drivers, long runs and sleep were not exercised.

| Input | Observation |
| --- | --- |
| Original layout | All 4,084 settings, 60 requests, 93 packets and credit assignments matched the reference |
| Same SM count with one moved TPC | 74 settings changed and the previous profile was rejected |
| 84 SMs and 12 memory sources | 4,232 settings and 97 packets fit the fixed bounds |
| 72 SMs and nine memory sources | 82 packets, a shifted start index and no credits for disabled groups. Split samples decoded at the supplied rates |
| Missing SM pair, inconsistent core count or bus width, different chip, changed cached operation | Rejected by the relevant layout, compatibility or cache check |

## Next qualification

* Compare the generated program with an independent capture on another GA102 card and repeat on the original card with a different driver. Check the physical slot formulas, credit allocation, request format, packet IDs and reference rates. Verify controlled loads, 3,000 intervals, overflow, sleep, cleanup, costs and fallback before claiming a new combination is qualified.
* Qualify GA104, GA106 and GA107 on physical devices against independent driver controls, resource requirements, metric units, packet format and trigger timing. Discovery cannot derive those from a board name or SM count. Keep ordinary GPU readings available on any mismatch.
