# NVIDIA context-switched SM counters

On 2026-12-13 we tested whether ProcGlass could attribute its 100 ms Execution graph to individual processes on an RTX 3080 Ti (GA102, driver 620.85.02, CUDA 13.5, Linux). **The driver can isolate the instruction count of one selected CUDA context. A second target cannot reserve the same counters concurrently on this configuration.** Keep the device-wide session and the separately labelled NVML activity rankings for the overview.

## What was measured

The experiments used two independent paths. The first collected counts inside a cooperating CUDA program with the [CUPTI range profiler](https://docs.nvidia.com/cupti/main/main.html). The second used the installed open NVIDIA driver interface from an external process to test discovery, permission, reservation and binding. The external probe stopped before programming counters. Neither test required sudo, a driver setting change or a new ProcGlass dependency.

### Instruction isolation

The target used one CUDA context. Each launch ran 1,048,576 threads. Each thread ran 16 iterations of 64 explicit FP32 fused multiply-add instructions, then stored one result. A calibration launch measured 1,162,870,784 executed thread instructions including loop and other overhead. Counts for three and seven launches scaled exactly. A range counted instructions with enabled predicates using the same `sm__thread_inst_executed_pred_on_realtime.sum` metric as ProcGlass. The profiler also collected `dram__bytes.sum` in the same pass.

For each trial we recorded 12 user ranges paced at 100 ms, with 10 bursts of 12 launches spaced 10 ms apart per active range. The competing process started before the first range and remained active through the last. The arithmetic competitor ran a separate FMA kernel. The streaming competitor repeatedly copied and modified two 64 MiB buffers and achieved 697 GB/s of effective throughput during its run.

| Target | Competing process | Instructions per range, minimum and maximum | Median reported DRAM bytes, MB |
| --- | --- | ---: | ---: |
| 120 launches | None added | 139,544,494,080 | 723.85 |
| 120 launches | Arithmetic | 139,544,494,080 | 531.49 |
| 120 launches | Streaming | 139,544,494,080 | 531.96 |
| Idle | Streaming | 0 | 0.01 |

All 36 active ranges matched 120 times the calibration count. All 12 idle ranges counted zero instructions. This verifies isolation for the tested context and workload. The DRAM readings varied with identical target instruction counts. They do not establish ownership of physical memory traffic. NVIDIA describes competing engines and shared DRAM in the [Nsight Compute profiling guide](https://docs.nvidia.com/nsight-compute/ProfilingGuide/index.html).

### What the driver allowed

- **Permission.** ProcGlass registers the device profiling event. That alone returned device permission 1 and context permission 0. Registering [the context profiling event](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/class/clb0ce.h) with `bIsDeviceEventCap` and the existing device capability descriptor returned 1 for both. The context event alone also worked for targeted reservations.
- **Target identity.** The two cooperating test processes reported their own driver client and channel-group handles, the inputs to [NVB2CC](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/class/clb2cc.h). The [channel lookup](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080fifo.h) returned eight channel IDs for each tested group. A concurrent FECS scheduling trace confirmed the active channel belonged to the corresponding group for both PIDs. We found no reverse lookup from PID or FECS channel ID to those handles in the checked interfaces. A process can own multiple groups.
- **Exclusivity.** A second CUPTI range session returned `CUPTI_ERROR_HARDWARE_BUSY` for both instruction-only and combined configurations. The external probe reproduced `NV_ERR_STATE_IN_USE` (0x63) for the second SM performance counter reservation alone and for the second hardware performance monitor reservation alone. Changing target order, using one or two driver clients, reserving both targets before binding, and enabling context switching on the output stream did not help. Each target succeeded individually.
- **Coexistence.** The ProcGlass device-wide profiler and targeted collection conflicted in both start orders. The driver allowed disjoint reservations of the SM counters for one context and a separate hardware monitor with a stream. This only tested binding. The existing device-wide configuration needs both resources. The [driver controls](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/common/sdk/nvidia/inc/ctrl/ctrlb0cc/ctrlb0ccprofiler.h) expose separate context-switch options. The distinct B1CC profiler class excludes GA102 in the [driver capability table](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/620.85.02/src/nvidia/generated/g_kern_hwpm_nvoc.c).

### Switching targets

The external probe preallocated two profiler objects on one driver client and reused backing memory. It alternated between two cooperating CUDA processes once every 100 ms. Each cycle reserved, bound, unbound and released the requested resources. The stream variant also allocated and freed the profiling stream. Each cell reports the median of 16 cycles after two warm-ups. Active targets each repeated a burst of 48 kernels followed by a 10 ms sleep.

| Resources | Idle targets, wall ms | Active targets, wall ms | Active targets, probe CPU ms |
| --- | ---: | ---: | ---: |
| SM counters | 2.01 | 2.30 | 2.25 |
| Hardware monitors and SM counters | 5.14 | 5.54 | 5.36 |
| Both plus context-switched stream | 12.39 | 15.31 | 14.43 |

These timings exclude counter programming, collection and decoding. They measure the tested reservation cycle, not a minimum for all designs. Even a free switch would leave the unobserved processes without measurements for that time. A future focused capture could temporarily yield the device-wide profiler and report the scope of one known context. First verify external readout, target discovery and reliable restoration on target exit.
