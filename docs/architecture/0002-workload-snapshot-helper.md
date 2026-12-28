# 0002. Privileged workload snapshots

Accepted 2026-12-08. [Implementation and qualification](../ROADMAP.md#r-047--collect-linux-process-counters-through-a-bpf-iterator-helper)

Procfs builds many small textual records on each scan. At a 100 ms cadence, repeated filesystem calls and kernel work account for most of the collector CPU. ProcGlass can request a batched snapshot from an optional Linux helper. The desktop keeps its normal user identity and retains ownership of sampling cadence, history, and presentation.

The helper loads its bundled BPF task iterator and owns its link. A client submits a fixed request over a local Unix sequence-packet socket. The helper opens an iterator for that request, collects into a bounded buffer, and replies with versioned numeric records and a capture interval in boot and monotonic time. The first implementation caps each batch at 2,048 process records and limits traversal inside each thread group. The reply records missing CPU values and a lower bound on omitted records. The manual listener verifies the client's UID.

The Arch package enables the systemd listening socket during installation. A connection activates the service, which checks kernel-supplied socket credentials at admission. It accepts a UID with an active local seat in logind, a peer in the administrative monitor group, or root. The check uses the UID so desktop app scopes created by the user manager work alongside processes inside a login session. Systemd starts the service on demand, and the service loads BPF only after admitting a client. The desktop continues to run with the launcher's privileges. [Socket policy and administrator controls](../BPF-COLLECTOR.md#systemd-deployment)

The collector polls an outstanding request alongside hardware deadlines. When fallback is enabled, a cold or reconnecting helper has up to three seconds for its first reply while the desktop samples through procfs. Once the helper responds, an unanswered request expires after one 100 ms interval. Helper and hardware deadlines share a nonblocking wait. The desktop joins numeric observations to slower metadata only when PID and start ticks match. The default desktop launch tries the deployment socket and then the development socket if the first connection fails. When a working connection is lost, capture records a process gap, uses four-second procfs and service scans, and retries the helper on a separate deadline. Switching sources establishes a new rate baseline. The 100 ms history keeps a bounded five-minute archive and uses the existing independently owned publication snapshots.

Kernel accounting parity and resource costs are qualified per field and deployment. [Development, deployment and qualification commands](../BPF-COLLECTOR.md)

## Integrated Intel counters

The same authenticated connection can carry an optional [integrated GPU sample](../BPF-COLLECTOR.md#integrated-intel-gpu-events). The helper selects the PCI device and a fixed set of six performance events. Clients cannot supply a path, PMU configuration or program. File descriptors stay in the helper. All clients share the same cumulative counters. Each recorder owns its sampling interval, baseline and rate conversion. The GPU read has its own boot and awake timestamps because the process iterator can take longer. The helper keeps no GPU history and releases the events when the last subscriber leaves.

A supported recorder uses local GPU reads until the helper returns usable events. The helper samples the clock and RC6 alongside the events when the GPU is runtime-active. A single timestamped series then replaces local GPU activity sampling for that adapter. The published adapter mode follows this source in both the timeline and tray. Losing the source restores the local gauge and clears both baselines. Only the live readout may keep the last completed interval for one more observed period. Historical queries use the capture boundaries even when the reply arrives late.

## DRM client discovery

At a GPU memory deadline the desktop can request [DRM client hints](../BPF-COLLECTOR.md#drm-client-discovery) on the existing process snapshot. The helper narrows the search to processes with a DRM file open under the peer UID. Only the desktop opens procfs entries and measures resident bytes, with its normal permissions and an independent observation time. A hint applies to one scan and cannot establish ownership, replace the process lifetime check or fill a gap. An incomplete search falls back to local discovery.
