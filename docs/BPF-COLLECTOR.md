# Linux BPF workload collector

Build the optional helper with a BPF-capable Clang, GNU Make, pkg-config, and the Linux development packages for libelf and zlib. The build uses the pinned libbpf source and compiles the bundled CO-RE iterator offline. Runtime loading needs the host's kernel BTF and support for task iterators and open-coded task iteration. The first snapshot exports process lifetime identities and cumulative scheduler CPU time.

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

The desktop requests a snapshot every 100 ms. A failed request resets the process counter baseline and normal four-second procfs workload capture can resume. `--workloads-bpf-strict [SOCKET]` keeps the fast workload path selected for measurement and records gaps on missed replies. The existing `--workloads` mode selects the ordinary four-second collector. `--workloads-procfs-100ms` selects the 100 ms procfs comparison.

The BPF backend currently reports process identity and scheduler CPU time. ProcGlass refreshes invocation metadata through procfs once a second and joins it by PID and start ticks. Per-process RSS and storage counters require their own parity checks before the BPF backend can publish them. Existing cgroup counters and GPU driver telemetry still supply their own observations.
