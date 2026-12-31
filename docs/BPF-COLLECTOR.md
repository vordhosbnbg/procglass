# Linux BPF workload collector

Build the optional helper with a BPF-capable Clang, GNU Make, pkg-config, and the Linux development packages for libelf, zlib, and libsystemd. The build uses the pinned libbpf source and compiles the bundled CO-RE iterator offline. Runtime loading needs the host's kernel BTF and support for task iterators and open-coded task iteration. The first snapshot exports process lifetime identities and cumulative scheduler CPU time. [Ownership and privilege boundary](architecture/0002-workload-snapshot-helper.md)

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

## Device I/O counters

`--check` also tests the independent block and network programs. Each source can be unavailable on kernels without the corresponding BTF types, tracing support or function targets. CPU, membership and RSS remain usable. A client requests the optional `deviceIo` field to attach the programs. The helper detaches them when the last requesting client disconnects. Older requests retain their original format.

- **Block submissions** measure read and write bytes submitted through `submit_bio` by the calling process. A partition submission appears on both the partition and its whole disk, keyed by major/minor and disk sequence. Never add those views together. Writeback may appear under a kernel worker. Cached reads can avoid the block layer entirely.
- **Network** measures TCP bytes accepted by send and returned by receive, using the socket's cached route and receive interface. UDP uses the packet route at submission and the input interface at consumption. The collector skips peek reads. It counts payload rather than wire overhead or retransmission volume. A route change, offload, unsupported socket path or missing interface can leave part of the traffic unattributed. Interface indices are scoped to the network namespace. The helper exports counters only, without addresses, ports or packet contents.

Each source holds at most 512 process-lifetime and device pairs. The helper preserves cumulative counters for independent readers and retires exited lifetimes after two seconds without activity and a complete task scan. A full table or an unresolved device increments the source's loss counter. The desktop can distinguish losses from missing programs and measured idle.

To check the manual helper, run `python3 tools/checkDeviceIo.py` from the checkout. The probe uses both IP versions on loopback and a temporary 64 KiB file. Choose a local filesystem with direct I/O support using `--directory PATH`. Use `--socket /run/procglass/collector.sock` for the installed helper.

## Integrated Intel GPU events

On the [supported single-GT i915 adapter](performance/intel-haswell.md), the helper can open four engine busy counters, graphics memory requests and GPU energy with its existing performance permission. Run `procglass-collector --check` with the service privileges to see the opened and readable masks. Bits 0 through 5 mean render/compute, copy, video, enhancement, graphics requests and energy. A mask of `0x3f` covers all six. Unsupported events leave independent gaps. An empty mask leaves the workload collector usable.

An iterator request with `intelGpu` puts a [192-byte sample](../src/collect/linux/IntelSample.hpp) immediately after the snapshot header, before the process records and optional device I/O trailer. The sample contains boot and awake timestamps, cumulative counts, enabled and running times, unit scales and available clock and RC6 readings. Requests with `keepIntelGpu` keep an existing subscription between samples without reading or transmitting GPU data. Omitting both flags or disconnecting releases that client's subscription. The final release closes the events. Requests without either flag keep their original wire format.

Normal startup and `--workloads-bpf` request this field while a supported GPU activity graph is tracked and the desktop lacks direct engine access. GPU reads follow the hardware interval. At longer intervals the intervening 100 ms workload requests only hold the events open. An old helper closes on the unknown request, so the recorder retries without Intel before dropping any device I/O or RSS fields. An empty event mask disables further requests on that connection. A fresh connection negotiates support again. Removing GPU tracking invalidates outstanding readings. Process ownership and GPU client memory scans stay in the ordinary desktop process.

## DRM client discovery

An optional `drmClient` bit on a process snapshot asks the helper to flag processes that have a DRM character device open. The reply uses the same bit in each matching process record’s `available` mask. The wire size is unchanged. The scheduler backend rejects the field. The helper loads its [task file iterator](../src/collect/linux/bpf/DrmFiles.bpf.c) on first use and walks files only on request. It reports matches for the requesting socket’s non-root UID, including devices other than the integrated GPU. The desktop must still verify access, driver, PCI address, DRM client ID and memory reading.

Only a complete traversal with at most 32,768 file entries and 2,048 DRM rows can provide hints. An unavailable iterator, a short or oversized result, a truncated process snapshot or a candidate missing from that snapshot leaves all flags clear. **No flags means use the ordinary scan.** It does not establish zero clients or zero bytes. The iterator exports no descriptor numbers, file names or buffer contents.

Normal startup and `--workloads-bpf` request the hints only when the Intel GPU RAM row needs a sample. The recorder waits for that process reply without blocking hardware capture, then reads accessible clients under its own UID. The memory timestamp remains the midpoint of the local scan. Removing the activity row can stop the performance counters while memory discovery continues independently. A failed request resumes the local scan. If an older helper closes on the new flag, the recorder retries without it before dropping other optional fields.

## Systemd deployment

The Arch `procglass` package includes both executables, the system units and the group definition. Installing it enables the system socket. Starting ProcGlass from an active local login activates the helper without additional setup. [Install ProcGlass on Arch](PACKAGING.md#install-on-arch-linux-x86-64)

For a source installation, build with `PROCGLASS_BUILD_COLLECTOR=ON` and install the helper, system units, and sysusers group definition with the distribution's installation prefix. Apply the group definition with `systemd-sysusers` and enable the listening unit with `sudo systemctl enable --now procglass-collector.socket`.

The helper checks kernel-supplied peer credentials when a client connects to `/run/procglass/collector.sock`. It grants access to UIDs with an active local seat in systemd-logind, members of the `procglass-monitor` group, and root. Admins can add a headless account to that group and refresh its login session. To limit access to the group, set `SocketMode=0660` in a drop-in for `procglass-collector.socket` and restart the socket and service.

The first connection starts a single service instance. It runs under a dedicated dynamic user with `CAP_BPF` and `CAP_PERFMON` and loads the iterator after an authorized connection. It collects on request and exits after 15 seconds with no clients. The socket remains ready for another client. See service diagnostics with `journalctl -u procglass-collector.service`.

If repeated startup failures stop the listener, correct the service error, then reset both units and restart the socket.

```sh
sudo systemctl reset-failed procglass-collector.service procglass-collector.socket
sudo systemctl restart procglass-collector.socket
```

## Desktop capture

Launch `procglass` for automatic workload capture. It tries the deployment socket first and the manual development socket when it cannot connect to the deployment socket. When a helper responds, the desktop requests process CPU, cgroup membership and RSS every 100 ms and reads cgroup service counters every 500 ms. It samples procfs and service counters every four seconds while the helper is unavailable, including during cold socket activation. It retries the helper and resumes fast capture with a fresh process CPU baseline. Hardware follows its own sampling setting.

Automatic and explicit interactive BPF capture request cumulative device counters at the 100 ms process cadence whenever Disk or Network graphs are tracked. The client matches block identities and disk sequences or interface indices and network namespaces against the hardware catalog. A helper that rejects the extension is retried without it, keeping RSS when available. `--workloads-bpf-strict` remains the CPU-only comparison path.

The RSS iterator uses the first available mapping to hold the address space while it reads the same RSS counters as procfs stat. Each process can report unavailable RSS independently. If the kernel rejects the RSS iterator, the helper loads the base CPU and cgroup iterator. If an older helper closes the connection on the RSS request, the desktop retries with CPU and cgroup fields. Both cases retain 100 ms CPU and cgroup capture. Run `procglass-collector --check` with the helper's privileges to see how many processes supplied RSS. [RSS qualification](performance/attribution.md#first-mapping-bpf-rss-at-100-ms)

The resident request also reads the global anonymous swap entry count from the same pinned address space. The helper reports swap availability independently of RSS. These estimates can differ from [Linux process status](https://docs.kernel.org/filesystems/proc.html) because per-CPU updates can still be outstanding. The ordinary four-second scan reads VmSwap directly. Both sources exclude shared-memory swap. Older helpers leave the two previously unused storage words zero, so a newer client can still show RSS and mark process swap unavailable. The fixed 56-byte record and request flags are unchanged.

Use `--workloads-bpf` to select the deployment socket explicitly, or pass a specific socket path.

```sh
procglass --workloads-bpf
procglass --workloads-bpf /run/procglass-dev/collector.sock
```

`--workloads` forces the four-second collector and `--no-workloads` records hardware alone. `--workloads-bpf-strict [SOCKET]` measures the CPU-only path and records gaps on missed replies. `--workloads-procfs-100ms` selects the 100 ms procfs comparison.

## Experimental scheduler events

The experimental helper uses the development socket directory and starts with its scheduler hooks detached. From the project root, run the helper and then start the desktop in another terminal.

```sh
sudo -n -- build/linux-collector-release/procglass-collector --manual-events "$(id -u)"
build/linux-clang-release/procglass --workloads-bpf-events
```

The desktop connects to `/run/procglass-dev/scheduler.sock`. The iterator can run on its own socket at the same time. Scheduler event capture starts when a client requests a snapshot and resets after the final client disconnects. Runtime is cumulative from the start of that capture. The recorder publishes a new baseline after loss or restart. The prototype observes cgroup membership while a process runs and can retain CPU from a process that exits between polls. The iterator remains the deployed backend. [Runtime accounting](https://raw.githubusercontent.com/torvalds/linux/master/kernel/sched/fair.c) · [Task exit tracepoint](https://raw.githubusercontent.com/torvalds/linux/master/include/trace/events/sched.h)

Iterator capture uses unified cgroup IDs to look up verified paths in a cgroup v2 cache. This tracks migration IDs at the sampling cadence. For new IDs, a background lookup uses a current member to verify the directory identity. The cache reconciles the tree every four seconds, and service counters are read every 500 ms. Paths stay unknown until a match is verified. CPU-only BPF capture can use procfs membership from the invocation metadata lookup. That lookup runs on first sight and revalidates successful entries every five seconds. Run the helper and client in the host PID, time and cgroup namespaces. Existing cgroup counters and GPU driver telemetry still supply their own observations. Procfs modes that collect all process fields supply both RSS and storage I/O. [Storage access results](performance/attribution.md#rss-and-storage-io-experiments)

The production iterator cadence met the warmed tray CPU target. The regular `--workloads` mode remains available for lower background overhead. [Qualification](performance/attribution.md#procglass-0120-retention-qualification)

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
