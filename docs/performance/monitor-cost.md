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
