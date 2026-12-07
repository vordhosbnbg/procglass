# Linux attribution source comparison

Measured 2026-12-07 on the [CPU baseline host](cpu-baseline.md) with the 0.3.1 Release probe, outside the desktop process. Both readers ran as the logged-in user. Each made ten observations at one-second intervals. Three rounds alternated the order of the readers. The first observation warmed the reusable storage. Each timing window covered 8.15 seconds and eight further scans. These are source costs before retention, grouping and rendering.

| Source | Entries per scan | Process CPU ms/s, three runs | Median scan wall time | Median end RSS | Median unavailable I/O readings |
| --- | ---: | --- | ---: | ---: | ---: |
| Process directories, including identity and invocation metadata | 410–411 | 18.43, 12.63, 17.57 | 16.33 ms | 4.52 MiB | 248 |
| Cgroup v2 hierarchy, CPU and one selected disk | 109 | 5.82, 3.82, 4.47 | 5.17 ms | 4.40 MiB | 108 |

Build the probe with `cmake --build --preset linux-clang-release --target procglass_attribution_probe`. Run the resulting `procglass_attribution_probe process` and `procglass_attribution_probe cgroup` separately. The six output fields are sample number, observed entries, scan wall microseconds, missed entries, capacity omissions and unavailable I/O readings. Use `tools/measureBaseline.py --pid "$probePid" --seconds 8.15` after the first sample. The probe uses the same disk selection as the hardware recorder.

The process reader retained the kernel name, accessible executable link, NUL-separated command line, parent PID, session, process group, controlling terminal, unified cgroup path and CPU start time. It read task CPU ticks, resident pages and the storage byte counters where accessible. A process could disappear during a scan. The default probe captured a maximum of 2,048 process records, 384 bytes of arguments and 512 bytes of executable path per process. A clipped argument or executable is marked. Stable workloads reuse scratch and record storage.

The cgroup reader opened at most 1,024 nodes and retained the directory inode, parent inode and path. Each CPU value includes descendants. Each disk value refers to the selected major and minor device. The root exported disk statistics on this host. Its subtree had CPU, memory and PID controllers enabled, so the 108 descendant groups had no `io.stat`. Missing device attribution must remain visible alongside the hardware totals. Task storage counters span devices and include I/O inherited from waited-for children. [Linux cgroup v2 counters](https://docs.kernel.org/admin-guide/cgroup-v2.html) · [Task storage accounting](https://man7.org/linux/man-pages/man5/proc_pid_io.5.html)

In a fresh user scope, three workers each consumed 90 ms of CPU and exited within 128 ms wall time. Neither endpoint process list contained any of their PIDs. The scope's inclusive CPU counter advanced 346,286 µs, including its launcher. The scope preserved evidence of the burst after all three workers exited. Its total alone could not supply their invocation identities.

Both full-tree scans cost more than the 2 CPU ms/s hardware-only tray budget. Compare cadence, metadata reuse and the cost of publishing retained observations before choosing the resident attribution policy. Re-run the desktop baseline with attribution enabled and disabled.
