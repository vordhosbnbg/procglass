# ProcGlass capture and rendering costs

Measured on 2026-12-13 on Arch Linux 7.3.8-zen1, i7-5820K (12 logical CPUs), RTX 3080 Ti, NVIDIA 620.85.02 and Plasma Wayland at 3840 × 2160, 119.88 Hz, 2× scale. The baseline is Clang Release 0.15.15 (`7c9ef18`). A CPU cost of 10 ms/s means 1% of one logical core. Timing thresholds are specific to this machine.

## Collecting one snapshot per 100 ms

An initial 19-second perf recording of the installed collector (3,090 cycle samples) put 23% in `copy_from_kernel_nofault`, 12% in `bpf_iter_task_next`, and another 31% in `get_pid_task`, `pid_nr_ns` and `radix_tree_next_chunk` combined. The original task iterator found every thread by ID, filtered for leaders, then walked each leader's thread group to add its CPU time. Direct reads of task fields alone left that first walk intact.

Median kernel snapshot elapsed time from the two timestamps in each reply, in ms. Separate short diagnostic runs on a live desktop with 410–420 processes, 78 scans per baseline field set and 60 per prototype. The third row requested device I/O too. Its separate map drain and socket transport follow the second timestamp.

| Requested fields | 0.15.15 | Direct reads | Process walk + direct reads |
| --- | ---: | ---: | ---: |
| CPU | 1.616 | 1.553 | 0.381 |
| CPU and RSS | 1.936 | 1.961 | 0.695 |
| CPU, RSS, cgroups and device I/O | 1.986 | 1.930 | 0.834 |

0.15.16 uses one iterator trigger filtered to the helper's TID. Under RCU it enumerates process leaders, takes a task reference while measuring each group, and publishes at most 2,048 rows in an 81,928-byte libbpf mapping. The synchronous read must replace a sentinel count before the helper can send any rows. There is one extra bounded allocation at load, one longer RCU read section and no new per-process cache. The existing sequence checks, first-VMA RSS read, unavailable fields, omission flag, socket format and 100 ms cadence remain. Kernels unable to load or map the batch program can use the streaming RSS or CPU-only iterator.

Run `python3 tools/checkTaskIterator.py --samples 50` against the manual helper to compare process birth ticks and stable RSS against procfs, exercise changing field masks, and measure two worker threads against the process CPU clock. Run `python3 tools/checkDeviceIo.py --directory build` on a local disk for direct I/O and TCP/UDP loopback. The prototype matched 416 stable lifetimes and 181 RSS readings, measured 3.834 of 3.835 CPU seconds and passed the I/O probe. No other kernel versions were available for native testing.

## Joining samples to process metadata

A 22-second userspace cycles profile of the original tray app put 12.5% in merging BPF results, 11.3% in processing samples, 10.0% in identifying processes and 5.2% in checking retained identities. In 0.15.17 the merge collects first sightings and refresh candidates during the original lookup and copies metadata when the lifetime or discovery timestamp changes. Cgroup membership and numeric counters are still updated independently. Parent lookup uses 4,096 two-byte hints with sorted collision checks. A linear join pairs successive sorted lifetimes. Expired process identities only need pruning when a slot has actually retired.

An A/B/B/A tray run used the same batch collector for both apps, six icons on a private D-Bus watcher, hardware and workload sampling every 100 ms, NVIDIA counters available, five seconds of warm-up and 12 seconds of measurement. The installed instance was closed. `perf stat` counted userspace instructions and cycles during 11 seconds of each run.

| App | Instructions, millions | Cycles, millions | App CPU ms/s | RSS MiB | Scheduled slices/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.15.15 | 108.6 / 109.0 | 170 / 145 | 24.54 / 27.64 | 54.8 / 54.5 | 73 / 71 |
| 0.15.17 | 82.3 / 81.8 | 113 / 127 | 24.28 / 28.58 | 54.8 / 54.8 | 69 / 73 |

This removes 25% of userspace instructions for about 11 KiB of bounded hints and candidate storage. Total app CPU overlapped. A separate 14-second cycles profile including the kernel on the optimized app attributed 57% to kernel symbols and 15% to the NVIDIA module. The app still pays for OS reads and device queries. CPU and scheduled slices here are deltas summed over persistent threads from Linux `schedstat`. Slices are a scheduling proxy, not exact wakeups.

The final 0.15.16 helper also matched 429 stable lifetimes and 189 stable resident values, recorded 3.831 CPU seconds against 3.831, and accounted for 37,236 loopback bytes and 65,536 direct disk bytes each way. A separate 45-scan repeat measured a full-field median of 2.008 ms on the old helper and 0.931 ms on the new helper.
