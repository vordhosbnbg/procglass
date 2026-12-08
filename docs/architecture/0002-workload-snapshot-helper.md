# 0002. Privileged workload snapshots

Accepted 2026-12-08. [Implementation and qualification](../ROADMAP.md#r-047--collect-linux-process-counters-through-a-bpf-iterator-helper)

Procfs builds many small textual records on each scan. At a 100 ms cadence, repeated filesystem calls and kernel work account for most of the collector CPU. ProcGlass can request a batched snapshot from an optional Linux helper. The desktop keeps its normal user identity and retains ownership of sampling cadence, history, and presentation.

The helper loads its bundled BPF task iterator and owns its link. A client submits a fixed request over a local Unix sequence-packet socket. The helper opens an iterator for that request, collects into a bounded buffer, and replies with versioned numeric records and a capture interval in boot and monotonic time. The first implementation caps each batch at 2,048 process records and limits traversal inside each thread group. The reply records missing CPU values and a lower bound on omitted records. The manual listener verifies the client's UID. Systemd deployment uses the same protocol and restricts access to the socket through its filesystem group and the service's peer credential checks.

The collector polls an outstanding request alongside hardware deadlines. An unanswered request expires after one 100 ms interval and cannot delay a hardware wake. The desktop joins numeric observations to slower metadata only when PID and start ticks match. On helper failure, capture records a gap and can resume through procfs at four seconds. Switching sources establishes a new rate baseline. The 100 ms history keeps a bounded five-minute archive and uses the existing independently owned publication snapshots.

Kernel accounting parity and resource costs are qualified per field and deployment. [Development, deployment and qualification commands](../BPF-COLLECTOR.md)
