# Linux BPF workload collector

Build the optional helper with a BPF-capable Clang, GNU Make, pkg-config, and the Linux development packages for libelf and zlib. The build uses the pinned libbpf source and compiles the bundled CO-RE iterator offline. [Ownership and privilege boundary](architecture/0002-workload-snapshot-helper.md). Runtime loading needs the host's kernel BTF and support for task iterators and open-coded task iteration. The first snapshot exports process lifetime identities and cumulative scheduler CPU time.

```sh
git submodule update --init external/libbpf
cmake -S . -B build/linux-collector-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DPROCGLASS_BUILD_APP=OFF -DPROCGLASS_BUILD_COLLECTOR=ON
cmake --build build/linux-collector-release --target procglass-collector
```

## Manual development launch

From your normal terminal, use the built helper to check kernel compatibility and take a single snapshot. This mode does not create a socket.

```sh
sudo -n -- build/linux-collector-release/procglass-collector --check
```

Start the foreground helper for your UID and use `Ctrl+C` to stop it. It keeps logs in the foreground terminal. It owns the listener and removes it when stopped.

```sh
sudo -n -- build/linux-collector-release/procglass-collector --manual "$(id -u)"
```

The development listener lives at `/run/procglass-dev/collector.sock`. The directory belongs to root and the helper checks each client's socket credentials against the requested UID. Use a terminal that permits privilege elevation. The operating system can deny elevation in an inherited `NoNewPrivs` context even when sudo is passwordless.

The iterator walks the CPU scheduler records of live threads and includes runtime already folded into the thread group for exited threads. It omits the CPU value when the thread group changes while it is being counted or exceeds the per-group work bound. When the transport record limit is reached, truncation reports a lower bound on omitted records. Kernel load and iterator failures appear in the helper log. Field parity and end-to-end performance qualification are tracked in roadmap items R-047 through R-049.

## Systemd deployment

Build with `PROCGLASS_BUILD_COLLECTOR=ON` and install the helper, its system units, and the sysusers group definition using the distribution's installation prefix. Apply the group definition with `systemd-sysusers` if the package manager does not do so automatically. Add the intended desktop user to the `procglass-monitor` group and refresh the login session so the new group takes effect.

Enable `procglass-collector.socket` in the system manager. The socket at `/run/procglass/collector.sock` accepts clients authorized by its group. The first client starts a single service instance. It runs under a dedicated dynamic user with `CAP_BPF` and `CAP_PERFMON` for the iterator. It collects on request and exits after 15 seconds with no clients. The socket remains ready for another client. See service diagnostics with `journalctl -u procglass-collector.service`.

## Desktop capture

Use the deployment socket by default or pass the development socket explicitly.

```sh
procglass --workloads-bpf
procglass --workloads-bpf /run/procglass-dev/collector.sock
```

The desktop requests a snapshot every 100 ms. A failed request resets the process counter baseline and normal four-second procfs workload capture can resume. `--workloads-bpf-strict [SOCKET]` measures the CPU-only path and records gaps on missed replies. The existing `--workloads` mode selects the ordinary four-second collector. `--workloads-procfs-100ms` selects the 100 ms procfs comparison.

## Experimental scheduler events

The experimental helper uses the development socket directory and starts with its scheduler hooks detached. From the project root, run the helper and then start the desktop in another terminal.

```sh
sudo -n -- build/linux-collector-release/procglass-collector --manual-events "$(id -u)"
build/linux-clang-release/procglass --workloads-bpf-events
```

The desktop connects to `/run/procglass-dev/scheduler.sock`. The iterator can run on its own socket at the same time. Scheduler event capture starts when a client requests a snapshot and resets after the final client disconnects. Runtime is cumulative from the start of that capture. The recorder publishes a new baseline after loss or restart. The prototype observes cgroup membership while a process runs and can retain CPU from a process that exits between polls. The iterator remains the deployed backend. [Runtime accounting](https://raw.githubusercontent.com/torvalds/linux/master/kernel/sched/fair.c) · [Task exit tracepoint](https://raw.githubusercontent.com/torvalds/linux/master/include/trace/events/sched.h)

The helper returns process identity and cumulative scheduler CPU time. `--workloads-bpf` also requests unified cgroup IDs and looks up verified paths in a cgroup v2 cache. This tracks migration IDs at the sampling cadence. For new IDs, a background lookup uses a current member to verify the directory identity. The cache reconciles the tree every four seconds, and service counters are read every 500 ms. Paths stay unknown until a match is verified. CPU-only BPF capture can use procfs membership from the invocation metadata lookup. That lookup runs on first sight and revalidates successful entries every five seconds. Run the helper and client in the host PID, time and cgroup namespaces. Existing cgroup counters and GPU driver telemetry still supply their own observations. Per-process RSS and storage I/O are available in procfs modes. [RSS work bounds and storage access results](performance/attribution.md#rss-and-storage-io-experiments)

Use the BPF mode when you explicitly need 100 ms workload capture and have a qualified helper. The regular `--workloads` mode uses four-second sampling for lower background overhead. [Paired benchmark and adoption decision](performance/attribution.md#paired-100-ms-desktop-benchmark)

## 100 ms parity and performance checks

For the initial CPU comparison, both desktop arms collect per-process identity and CPU every 100 ms and refresh process metadata every second. Both use the same cgroup and GPU collectors, hardware interval and five-minute workload history. The faster all-field procfs mode is a separate reference. It has additional per-process RSS and storage coverage.

```sh
cmake --build --preset linux-clang-release --target procglass procglass_workload_cpu_probe
build/linux-clang-release/procglass_workload_cpu_probe parity /run/procglass-dev/collector.sock
build/linux-clang-release/procglass_workload_cpu_probe procfs 120
build/linux-clang-release/procglass_workload_cpu_probe bpf /run/procglass-dev/collector.sock 120
```

The parity probe brackets each BPF observation with procfs observations of a process running two CPU workers. It checks start ticks and cumulative CPU, then repeats after the workers exit. The first request can wait up to three seconds for systemd activation and kernel verification. The timing probe uses this allowance during warm-up and keeps a 100 ms deadline for all measured requests. It reports records, omissions or unavailable counters, missed deadlines and render-independent client CPU. Its listener PID describes the peer that created the Unix socket. With systemd activation, take the actual service PID from `systemctl show -p MainPID --value procglass-collector.service`.

On a Plasma test session set to 120 Hz, run the desktop comparison using the running collector's actual PID. The Python probe requires PyGObject, KWin, a StatusNotifier host, CMake and Ninja. It rotates the source order, warms each process, measures the unopened tray, an eight-job build and the visible six-row window, and repeats all three cases with diagnostic tracing. The default 32 seconds warms the displayed viewport. Use `--warmup 302` to qualify mature retention. Keep the system awake during a run.

The JSON records high-resolution per-process and combined CPU time, the user/kernel split at procfs tick resolution, whole-machine kernel CPU, RSS and voluntary context switches. The diagnostic pass records the desktop acquisition time, helper iterator time, coverage and capture spacing. It counts every scheduled slot in each measurement window and flags slots whose result was missing or completed at least one sample period late. Live presentation feedback is collected in the same pass.

```sh
python3 tools/benchmarkWorkloadSources.py build/linux-clang-release/procglass \
  build/profiles/workload-sources --helper-pid "$collectorPid" \
  --probe build/linux-clang-release/procglass_workload_cpu_probe
```

Use `--baseline-only` for the procfs arms when the real iterator is unavailable. Successful tests with a synthetic socket peer establish transport and fallback behavior. Kernel CPU parity and the BPF half of the performance comparison require a live privileged helper.

To compare two desktop versions using the same rich iterator capture, supply the old binary as the reference. This command runs two pairs with reversed order, five-minute retention warmups and separate diagnostic traces. Select `--mode four-second` for the ordinary workload control. [Warmed comparison](performance/attribution.md#warmed-desktop-comparison)

```sh
python3 tools/benchmarkWorkloadSources.py build/linux-clang-release/procglass \
  build/profiles/workload-versions --helper-pid "$collectorPid" \
  --reference-desktop "$referenceProcGlass" --mode reference --mode iterator \
  --rounds 2 --warmup 302 --trace-warmup 12 --seconds 20
```
