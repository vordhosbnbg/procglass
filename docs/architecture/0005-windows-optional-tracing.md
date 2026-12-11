# 0005. Keep Windows event tracing optional

Accepted 2026-12-12. [Roadmap](../ROADMAP.md)

The Windows monitor uses supported read-only counters at its normal sampling cadence. An ETW recorder would supply short-lived process and scheduling detail while a user explicitly arms a recording. The normal monitor has no ETW session, elevation or background service requirement.

Start with a trace limited to process lifetime and scheduler events. Prove process identity using lifetime events, then join samples only when their intervals overlap an established lifetime. Missing process lifetime or event schemas leave the attribution unresolved. Add disk or GPU providers separately after measuring their event volume and demonstrating that their events identify the resource and scope the UI describes.

Use one uniquely named real-time session, a bounded provider mask and one dedicated consumer thread. As a starting limit for measurement, request a 4 MiB kernel buffer budget and retain 16 MiB of normalized events for at most 30 seconds. Measure the actual ETW buffers allocated before choosing production limits. Stop and surface pressure if the buffer pool exceeds the qualified budget. Overwrite whole old records during rolling capture and publish only owned data. Keep names and other variable-sized payloads in a separately bounded catalog. Leave command lines and file paths disabled until a specific trace mode requires them.

Read raw QPC timestamps and map them using a bracketed calibration against the capture clock. Tag suspend and recalibration boundaries. Record lost events, lost ETW buffers and local queue overflow separately. Any loss invalidates joins across the affected span until the relevant lifetime or state is established again. Stop the trace cleanly on timeout or explicit stop, and join the consumer before releasing buffers. If the selected providers or account lack access, report that failure in the optional mode while ordinary monitoring continues.

Qualify the optional recorder on a reproducible parallel build, including workers that finish between samples, capture-time alignment, kernel and user CPU costs, peak memory and loss under pressure. [ETW consumer behavior](https://learn.microsoft.com/windows/win32/etw/consuming-events) · [Session buffer limits](https://learn.microsoft.com/windows/win32/api/evntrace/ns-evntrace-event_trace_properties)
