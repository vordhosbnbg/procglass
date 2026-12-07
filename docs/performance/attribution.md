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

## Resident capture

ProcGlass 0.3.3 enables workload capture with `--workloads`. The two readers share the existing timer. Hardware still samples once a second. Workload scans run every four seconds and use the midpoint of the scan for their capture time. Idle wakeups between scans prepare no workload buffers. The archive retains five minutes, at most 76 frames, 3,072 observations per frame and 6,144 distinct metadata versions. It reports omitted observations when a limit is reached. The tray reads hardware history. An open window copies the workload archive on a new revision and owns its copy while inspecting it.

The table covers three alternating cold-tray runs per mode on the baseline host. Each idle window lasted 12 seconds after a 4.5-second warm-up. It was followed by the same clean, eight-way build used for the hardware baseline. The table gives medians, with individual idle CPU measurements in parentheses. Tracing was disabled and the Vulkan loader was absent before the first open. Build CPU measures the monitoring process during the build.

| Tray mode | Idle CPU ms/s | Idle RSS | Idle voluntary switches/s | Build CPU ms/s | Build RSS |
| --- | ---: | ---: | ---: | ---: | ---: |
| Hardware | 1.00 (1.01, 0.74, 1.00) | 9.77 MiB | 6.00 | 0.75 | 9.77 MiB |
| Hardware and workloads | 7.96 (8.64, 5.54, 7.96) | 10.57 MiB | 6.00 | 4.43 | 10.68 MiB |

The workload scans added 6.96 CPU ms/s to the median idle result and 0.80 MiB to early RSS. After 304.5 seconds of unopened workload capture, a separate 12-second measurement used 13.72 MiB RSS, 7.30 CPU ms/s and six voluntary switches/s with the full retention window. Workload capture stays opt-in to preserve the default 2 CPU ms/s tray budget. Process churn and permissions affect scan cost and coverage. Timing on this workstation includes other desktop activity.

In a pseudo-terminal, one shell launched two simultaneous `cmake --build` processes and a standalone Clang invocation. Each Ninja runner started the same unfamiliar CPU worker in its own process group. A transient user service ran concurrently. A reader first requested the archive after both builds exited. Five scans remained at 17 seconds. Each worker had measured CPU and retained its own CMake PID through its Ninja parent. The independent compiler and the user service retained separate identities. A worker creating another process group inside an observed job keeps that job's ancestry. Workers missed entirely between scans can appear only in aggregate counters.
