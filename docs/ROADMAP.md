# ProcGlass roadmap

Updated 2026-12-07. The default executable records a CPU tray graph and synchronized CPU, RAM, disk, network and per-adapter GPU and VRAM history for the Vulkan timeline. Opt-in workload capture retains observed processes and service activity. The desktop also supports deterministic replay. [Build and run](../README.md) · [Ownership decision](architecture/0001-history-and-presentation.md)

Stable IDs survive reordering. **Pending** items describe the implementation path. **Exploration** items preserve a question, its prerequisites, and the evidence needed to adopt a solution. Move an item to **In progress** when work begins and to **Done** after its acceptance checks pass. Record the date, preset, checks run, and outstanding platform limits. Keep long results in a linked report when needed. Run `python3 tools/checkRoadmap.py` after moving or adding items.

## Pending

### R-040 · Retain chart geometry on the GPU and scroll it in capture time

**Depends on** R-039. Make retained Vulkan geometry the default path for hardware and workload plots. Keep timestamps in geometry local to the retained history. Apply the visible time range, axis and clipping at draw time. Append or replace changed buffer regions on sample updates and protect storage still in use by submitted frames. Preserve arbitrary zoom intervals, fractional motion, line thickness, fills, pressure bands and gaps at the plot edges.

**Accept when** translating a prepared chart between samples performs zero history scans, chart tessellations and history-buffer uploads. Compare pixels against fresh renders at 0, ¼, ½, ¾ and 1 physical pixel, then at arbitrary zoom and fractional display scale. Exercise resizes, device reordering, stack changes and renderer recreation. Verify peaks, clipped steps and empty intervals at both viewport edges.

### R-041 · Update inspection and window controls independently of chart motion

**Depends on** R-040. Keep chart motion independent of ImGui layout and text formatting. Reuse window chrome, labels and controls until their content or layout changes. Update moving ticks, time readouts, peak annotations and selection overlays where their displayed positions or values change. Pointer movement queries the hovered row and captured interval. A stationary pointer over a moving timeline still inspects the time passing underneath it.

**Accept when** scroll-only frames cause zero ImGui layout passes, and pointer-only frames update the cursor, readouts and tooltip without rebuilding the plot. A pinned, stationary view sleeps between visible changes. Verify contributor and peak settings, keyboard pins, Settings, theme and font-scale changes, and responsive row layout against the existing UI.

### R-042 · Pace moving charts to the active display and sleep when stationary

**Depends on** R-040, R-041. Drive live following, panning and eased transitions at the display’s presentation cadence. Coalesce pending sample and input changes into the next frame and bound queued work so navigation responds promptly. Preserve the configurable hardware sampling interval, four-second workload scans and **Animate transitions** setting. Stop animation wakes on occlusion, minimize and close-to-tray. Resume with fresh history and the current pin.

**Accept when** presentation timestamps show evenly spaced, distinct chart positions on a 120 Hz output as well as correct pacing at 60 Hz. At the default 100 ms sampling interval, verify intermediate positions across approximately twelve refreshes. Exercise a display refresh change, an interrupted zoom and a stalled sample. Check that stationary views have no animation timer, minimized windows submit zero frames, and tray sampling continues.

### R-043 · Compare the retained renderer with compositor-only scrolling on physical 120 Hz hardware

**Depends on** R-038 through R-042. Compare the integrated Release renderer with the KWin experiment that attaches one chart image containing four rasterized offsets and queues integer viewport crops through Wayland FIFO. A single fractional crop on the tested backend repeated pixels at ¼ pixel. The four-offset fixture matched fresh images at all four phases and presented 720 positions at 119.85 Hz on a virtual output. Its 13.2 MiB buffer held prepared data. Four-position batches used 0.15–0.19% of one client CPU core with about 33 ms queued. Twelve used 0.08–0.09% with about 100 ms queued and roughly 4.5% compositor CPU. These are comparison measurements for steady scrolling.

**Accept when** a matched run on the physical 120 Hz display records ProcGlass and KWin CPU separately and combined, GPU time where available, memory, wakeups, frame spacing, dropped presentations and input-to-visible latency. Include live sample and overlay updates, pinned idle, zoom, hover and minimize. Compare captured pixels at fractional motion, arbitrary zoom and fractional scale. Report virtual-output results separately and identify unavailable counters. Keep retained Vulkan as the portable default. Decide whether an optional compositor path earns its memory and input-latency costs from the measurements, and record that decision with the milestone results.

## In progress

### R-039 · Update chart spans and joins as samples arrive

**Depends on** R-038. Append changed readings with their capture-time bounds. Update the newest chart span, its join with the previous span, and any affected peak or pixel bucket. Evict expired history and invalidate the affected series when its source, axis or level of detail changes. For a 900-pixel plot covering 30 seconds, one 100 ms sample ordinarily adds just three pixels of history. Batch contiguous staircase geometry and fills, splitting at gaps. Compare the earlier one-polyline-per-run prototype with the existing 1.3-pixel antialiased steps, including the corners.

**Accept when** appending a sample on a stable axis updates bounded data for the affected series without copying or tessellating its entire history. Replay must agree with a fresh build across bucket boundaries, a departing maximum, ring wrap, gaps and adapter switches. Preserve simultaneous per-core stack values and observed workload coverage. Record cache byte limits, eviction behavior and tray-only cost.

**Publication, 0.8.4.** A warm desktop or tray reader copies only newly retained intervals at publication. The reader owns its storage. A delayed reader catches up from at most two contiguous runs, including after producer wrap. Three 64-bit counters per ring track stream identity and progress. Both Clang presets passed 23/23, including counted-copy, oldest-boundary clipping and independent reader checks. In a Release fixture with 3,001 retained 100 ms observations, aggregate hardware, VRAM and one named disk, median publication time over seven runs of 3,000 samples fell from 41.14 to 0.68 µs for the desktop and 3.46 to 1.46 µs for the tray, with matching checksums. On the baseline’s virtual 60 Hz live workload, whole-process CPU was 10.77% before and 10.89% after while scrolling, and 1.19% before and 1.28% after in the closed tray (one five-second observation each, one core = 100%). Chart spans, peaks, joins and draw geometry still use their previous update paths.

## Exploration

### R-011 · Arm a bounded high-resolution Linux capture

**Depends on** R-005, R-008. **Area** Tracing. Decide which additional detail is affordable during a bounded recording.

Prototype a userspace recorder using existing Linux tracing facilities. Evaluate Perfetto/ftrace for process fork, exec, exit, scheduler switches and wakeups, and block request issue/completion. Buffer timestamped events independently of UI refresh. Freeze recent history after a hitch. Give the trace explicit limits and lost-event markers. Keep the desktop unprivileged and isolate any required permissions in an optional recorder. Consider eBPF aggregation only if measured event volume justifies another backend.

**Decision evidence** Align a real parallel build’s rolling one-second CPU history with its thread execution slices. Check short-lived workers, time running versus runnable, clock alignment, raw-buffer retention, lost events and wall-time overhead. Distinguish cached file reads from device I/O and check attribution across asynchronous writeback. Verify ordinary monitoring still works when recording permission is unavailable. The UI must identify which detail was recorded before the incident.

### R-012 · Establish which allocation, DRAM, and GPU tracks are defensible

**Depends on** R-005, R-009. **Area** Optional collectors.

Evaluate resident-memory snapshots separately from allocation traffic. A game can reuse an arena with little change in resident memory. Try scoped allocator hooks, a profiler, or application counters for allocation/free events. Memory-controller bandwidth often describes a machine or socket. Expose per-workload DRAM reads only with supported attribution. Probe per-client DRM engine counters in `/proc/<pid>/fdinfo` and NVIDIA NVML process utilization according to the host driver. Distinguish sampled engine utilization from GPU command duration.

**Decision evidence** Document scope, units, cadence, overhead, permissions, and fallback per source. Exercise allocation churn with stable residency, then a sustained resident increase. On a supported GPU, inspect a burst and idle interval without counting duplicated client handles twice. Disable unsupported tracks or identify their broader scope. Include driver and device details in the result.

### R-013 · Follow application events through a scene load or build

**Depends on** R-011, R-012. **Area** Instrumentation and UX.

Use an opt-in instrumented fixture with named events and correlation IDs. For a scene load, align asset read, CPU decode, allocations and residency, GPU upload, and the first frame that uses the asset. Consider Perfetto track-event flows and calibrated Vulkan timestamps. For a build, follow an observed source/object through compile and link. Keep names and relationships supplied by the workload distinct from events that merely overlap in time.

**Decision evidence** Select a span to see work done and memory retained afterward. Zoom from several seconds down to recorded operations with the selected event anchored. Follow one asset across tracks and show a wait dependency only when the capture establishes it. An uninstrumented program remains useful via its hardware/resource tracks.

### R-014 · Evaluate a core view and recurring bursts

**Depends on** R-006, R-007. **Area** Visual exploration.

Try a per-core history grid for the case where one saturated core resembles a small load spread across the machine. Try selecting a burst and finding similar intervals in retained history, then checking which observed workloads recur. Keep both interactions optional so they can be evaluated against the simple hardware overview.

**Decision evidence** Use fixtures with equal aggregate CPU and different core distributions, and periodic bursts with one longer outlier. Check that the displays reveal the difference at a glance and quantify the query and rendering cost. Label pattern similarity separately from process identity.

### R-015 · Qualify delivery and preserve a path to other desktops

**Depends on** R-004, R-005. **Area** Build, release and portability.

Test a clean Linux build, the headless configuration, and the packaged executable with its desktop entry, icons, and dependency notices. Establish a small hosted correctness job and diagnostic sanitizer presets as the collector becomes concurrent. Record actual native Wayland versus X11/Xwayland validation, and distinguish real panel checks from headless fixtures. Keep persistent preferences and platform paths owned by the desktop layer.

**Decision evidence** A fresh recursive Git clone configures and builds offline once its submodules are present, and a release installation opens the app through desktop integration. Core queries and replay fixtures remain usable independently of Linux, SDL, and Vulkan. Revisit additional operating systems when there is a concrete port target. The initial monitoring scope is read-only.

## Done

### R-038 · Measure the work done on each kind of frame

**Depends on** R-005. Establish a repeatable Release baseline for the 120 Hz rendering milestone, R-038 through R-043. Start with the six-row overview at 1200 × 820, a 30-second window, 100 ms hardware sampling, one peak label and a stationary pointer. Include a deterministic replay with steps, a brief peak and a gap. R-005 records the existing 60 Hz baseline of 16 Vulkan draws and about 0.88 MiB of geometry copied per frame.

**Accept when** a trace distinguishes sample arrival, scroll-only motion, pointer inspection and layout change. Count history scans, chart tessellations, history/geometry upload bytes, ImGui layout passes, submissions and presentations. Record allocations after warm-up. Measure CPU in separate uninstrumented runs. Repeat a pinned view, live follow, scrubbing and tray-only capture so costs moved to another mode remain visible.

**Completed 2026-12-07 in 0.8.3.** Frame diagnostics identify redraw causes and count plot scans, tessellation, chart vertices, ImGui layouts and allocations, upload bytes, submissions and queued presentations. Wayland feedback independently confirms display or discard. In the 60 Hz live run, KWin presented all 300 live frames, 169 scrubbing frames and 50 pinned frames in their respective windows. The closed tray submitted zero. The median animation-only frame still built 13 series and copied 906,768 bytes. Both Clang presets passed all 23 CTests. Live and replay tray lifecycle checks passed on Wayland and Xwayland. The workload, allocation scope, CPU measurements and reproduction commands are in the [chart rendering baseline](performance/chart-rendering.md).

### R-036 · Show up to three contributors on chart hover

Add a persistent integer **Hover contributors** setting from 0 through 3. On each main-window chart, resolve the resource, device or workload and time under the pointer. List up to the configured count in descending order, with an observed identity and a contribution in meaningful units. Reuse the CPU, RAM and device-scoped storage ranking in R-009. For Network, GPU and VRAM, use attributable counters for the displayed device where available. Document coverage and show a concise unavailable state when attribution is unsupported, disabled or missing. Clearly identify the covering workload scan interval when its cadence is coarser than the hardware chart.

**Accept when** moving across two known bursts changes the ranking at the correct historical interval, switching devices changes the ranking source, and gaps never reuse the last list. Exercise all four counts, ties, fewer contributors than requested and a workload that has already exited. At zero, skip the hover ranking query. Preserve the existing value and per-core tooltips, and check pointer latency on a busy replay.

**Verified 2026-12-07 in 0.7.14.** The independent, persistent slider defaults to three. Moving across CPU, RAM, startup disk and workload tracks uses the covering four-second scan. A whole process job ranks the root for storage, where task counters include waited-for children. A scoped CPU track can still identify a worker that has exited. Measured zero, unavailable counters, missing scans and disabled capture have distinct presentations. At zero the UI bypasses the query. Both Clang presets passed all 23 tests, including all counts, ties, exact boundaries, gaps and expired-worker observations. In private Plasma, hovering CPU showed the replay’s cmake family and rate, moving before capture cleared it, and live hardware-only mode identified disabled workload capture. On a 2,048-task, 75-frame Release replay, 20,000 pointer queries averaged 0.024 µs within a scan and 21.01 µs crossing a scan boundary.

**GPU and VRAM attribution verified in 0.7.15.** Optional four-second scans record the last driver-reported process SM activity within the scan and per-process VRAM at its end. NVIDIA graphics and compute lists are joined by PID without double counting. An identity must span both scans. Suspended or inaccessible devices, missing driver readings, and PID reuse leave the corresponding contribution unavailable. Only the top three observed identities per adapter and metric are retained per frame. Replay changed the first VRAM contributor from cmake (192 MiB) to asset-reader (768 MiB) at the same pin when switching adapters. Private Plasma on the host’s RTX 3080 Ti showed live VRAM by PID and SM activity. All 23 tests passed in both Clang presets, including adapter gaps, measured idle and PID reuse. On this host 100 warm Release client queries averaged 2.07 ms with eight GPU clients versus 0.03 µs with GPU and VRAM disabled. Hardware-only capture makes no client queries. Linux drivers without the NVML process APIs currently show unavailable attribution. [NVML device queries](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlDeviceQueries.html)

**Completed 2026-12-07 in 0.8.0.** Each selected disk ranks services and scopes from its own major/minor counters. A new generation or break in tracking requires a fresh counter pair. Fixtures verified nested-unit subtraction, device replacement, re-enable gaps and a change of CPU leader exactly at a four-second scan boundary. In Plasma replay at the same pin, the first disk ranked job-02.scope and the second ranked job-03.scope. All four hover settings persisted independently of peak labels. Zero removed the tooltip. The stacked CPU tooltip kept the per-core readings above the contributors. Hovering the cmake CPU track at 9.5 seconds identified three clang++ workers from the 8–12 s scan, including PID 103 after exit. All 23 tests passed in both Clang presets. A 1,000-cgroup Release replay, timed across 400 warm scans in each of three runs, took a median 156 µs for one disk and 186 µs for two. The default hardware-only tray runs no workload collector.

**Live coverage.** The host exposed three whole disks but its cgroup v2 root delegated CPU, memory and PIDs without delegating the I/O controller. Hardware throughput remained available and per-unit disk attribution correctly had no measurement. The cgroup filesystem fixture and native two-disk replay verified positive per-unit rates. Network hover identifies unavailable per-interface process counters. R-012 retains the DRM client-counter investigation for other GPU drivers.

**Release group.** Version 0.8.0 completes R-031 through R-037.

### R-037 · Mark and label up to three recorded peaks per chart

Add a separate persistent integer **Peak labels** setting from 0 through 3. For each chart, find up to that many distinct peaks in the visible time range and place the recorded value and unit beside each marker. Use the original measurement and timestamp even when several samples share a screen pixel. Treat a flat-topped burst as one peak, resolve ties consistently, and preserve gaps. On multi-series charts, identify the series and apply the count to the chart as a whole. Keep pressure on its separately labeled scale.

**Accept when** a replay with isolated spikes, a plateau, equal peaks and a gap produces the expected values and timestamps at both close and wide zoom. Check all four counts, live following, panning, adapter changes, narrow windows and fractional scaling. Labels must remain legible near the plot edges or near one another and leave the hover cursor usable. At zero, skip peak annotation work.

**Peak detection verified 2026-12-07 in 0.7.12.** The plot retains up to three original observations per series for annotation. The first observation on a flat summit identifies it. Equal heights use the earliest recorded time. Gaps terminate a run. A focused fixture resolves two equal spikes, a plateau and a gap in both one pixel and 800 pixels, checks viewport clipping, and exercises counts zero through three. Both Clang presets passed all 23 tests. On a Release replay of 3,000 two-direction disk samples, 2,000 plot preparations averaged 6.88 µs with peak detection off and 12.96 µs with it on for 30 seconds, and 67.27 and 109.50 µs for five minutes. Peak detection runs only in the open timeline.

**Completed 2026-12-07 in 0.7.13.** Hardware and workload charts share the persistent 0–3 setting (default one). Series compete for the chart’s label budget by fraction of their own axis. Labels carry the series, value and unit, avoid one another and the hover cursor, and stay inside the plot. The UI omits a label if no legible position fits. Clang Debug and Release passed all 23 tests, including preference round-trips and malformed counts. In a private Plasma Wayland replay, all four slider values persisted. At 100% scale the disk chart labeled read and pressure peaks according to rank. At 150%, after panning and switching adapters, the discrete adapter’s 92% utilization and 6.0 GiB VRAM peaks stayed visible in a 730-logical-pixel window. The tray performs no annotation work.

### R-034 · Identify available devices and track the chosen graph sources

Give each configurable graph a resource identity and, where applicable, a device identity. Discover disks, network interfaces and graphics adapters for the editor in R-035. Support simultaneous histories for selected devices of the same kind. Disk and Network currently capture one startup-selected device each. Preserve their existing defaults and explicit environment overrides for an unconfigured layout. Distinguish whole disks, partitions and virtual devices in the picker. Each device-bound readout, interval summary and contributor query must use the named device.

Make the tracking choice effective in the recorder, including while the window is closed. Share reads when multiple graphs need the same source. Release unneeded sampling work when its last consumer is removed, accounting for the CPU tray and the default GPU adapter selector. A newly tracked device starts with its first real observation. Reordering a graph preserves its retained history. Keep device identities and history storage bounded, and persist the chosen sources across restarts.

**Accept when** two disks, interfaces or adapters with deliberately different activity can be distinguished at the same timestamp. Removing one source preserves the other’s history. Exercise a missing or replaced device and verify that an old pin never acquires the replacement’s data. Measure collection cost with one and several tracked devices.

**Discovery verified 2026-12-07 in 0.7.7.** Startup now inventories up to 32 block devices, 32 interfaces and 16 PCI adapters. The configured disk or interface gets priority at the catalog limit. Whole disks, partitions, virtual disks and virtual interfaces carry distinct types. Disk identities use hardware IDs or device-mapper/RAID UUIDs where available. Hardware interfaces use their permanent address and port location, with sysfs location as fallback. PCI adapters keep their bus address independently of the model label. Replay has two devices of each kind. Both Clang presets passed all 22 tests, including renamed devices, replacement and duplicate disk IDs, partitions, virtual interfaces and bounded discovery. Per-device recording, selection persistence and collection measurements remain open.

**Recorder verified 2026-12-07 in 0.7.8.** Graph identities now resolve to bounded recorder source sets. The default GPU selector retains all adapters, while separately bound GPU and VRAM rows can request just their own counters. The recorder can skip unselected I/O, RAM, pressure and logical-CPU reads while continuing aggregate CPU capture for the tray. Every extra disk or interface with measurements uses at most 96,032 bytes per five-minute history at 100 ms. Open sysfs device directories and disk generation stamps protect against device replacement. In Release, 2,000 polls took 23.25 µs of CPU time per poll for one disk and 141.61 µs for three disks and two interfaces together, with GPU and RAM sampling off. Both Clang presets passed all 23 tests. Replay tests covered independent device rates, interruptions on one disk, and unchanged source sets after reordering. The desktop still uses the default layout. Wiring saved graph choices to the live and replay windows, the editor, and scoped contributor inspection remains open.

**Saved sources verified 2026-12-07 in 0.7.9.** The desktop reads the saved row order and device identities before starting capture. Each chart prepares its own metrics, units, historical readouts and interval summary. In a native Plasma replay a saved layout displayed two disks with separate read/write bursts, two network interfaces, discrete-GPU utilization and integrated VRAM at the same pin. Focus traversed both rows of each resource without moving the pin. Both Clang presets passed all 23 tests. Additional checks cover an explicitly empty layout, key-file escaping, a missing disk and changing the projected device in a pinned viewport. Workload disk attribution currently covers the startup-selected disk. R-035 adds the controls for changing this layout.

**Completed 2026-12-07 in 0.7.11.** The R-035 editor applies tracking changes during capture and saves them for startup. Disabling a device invalidates its pending counter pair, including a sample already in flight. A regression removed and re-added one of two disks between 100 ms observations. Its old pin kept its original rate, its disabled interval remained a gap, and the other disk retained continuous coverage. Reordering leaves the recorder source set untouched. All 23 tests passed in both Clang presets. The live collection measurements, device-replacement fixture and native simultaneous replay readings are recorded above. Named disks have their own hardware interval inspector. R-036 adds device-specific hover attribution.

### R-035 · Edit the graph layout with add, remove and drag handles

Provide a dedicated graph edit mode in the main window. **+** opens a picker of available graphs and devices. **−** removes the chosen graph. Give each displayed graph a dedicated reorder handle. Show these controls only in edit mode. Dragging the handle changes row order and gives visible feedback about the drop position. Keep plot selection, middle-button panning and Ctrl+scroll zoom usable in normal viewing. Save the chosen rows, devices and order for the next launch.

**Accept when** a user can add a second device graph, drag it from last to first, remove another row and recover the same layout after restart. A pin and the focused graph follow their identities through a reorder. Removing the last row leaves an accessible **+**. Check cancellation of a drag, scrolling through a long layout and handle hit targets at fractional desktop scale.

**Completed 2026-12-07 in 0.7.10.** Edit graphs opens a list with dedicated grip and removal controls. The + picker identifies physical and virtual devices and partitions. In native Plasma replay a pointer added a second disk, cancelled a drag with Escape, moved the disk from last to first, and removed the network row. Done editing restored the same RAM focus and time selection. A fresh process recovered the saved order. At 150% desktop scale the grip reordered rows and a short window scrolled through the edit list. The ImGui fixture also removed every graph and opened the picker from the empty list. All 23 tests passed in both Clang presets.

### R-033 · Make startup and close-to-tray behavior independently configurable

Add two persistent Settings checkboxes named **Minimize to tray on close** and **Start minimized in tray**. Default both on to preserve the current first-run behavior. The first takes effect on the next window close, including the custom X and the window-manager close action. When enabled, capture continues and the panel can reopen the same view. When disabled, closing quits. The second determines whether a new launch opens the main window. An explicit Quit always exits. If the tray is unavailable, start visibly and allow the window to close normally.

**Accept when** all four combinations work across actual restarts in Plasma. Verify ongoing capture and a preserved pin after closing to the tray, ordinary title-bar minimize, explicit Quit, and launch and close without a tray host. Apply the startup preference before creating the window or Vulkan renderer.

**Completed 2026-12-07 in 0.7.6.** Both checkboxes take effect independently and persist in the XDG configuration directory. A native Plasma Wayland replay changed them through Settings and exercised all four combinations across process restarts. A tray-only launch sampled without loading Vulkan. The custom X and the window-manager close request each preserved the pin and allowed capture to advance when hiding was enabled, and exited when it was disabled. Ordinary minimize, tray restore, explicit Quit, and visible startup and exit without a session bus also passed. All 21 CTests passed in Clang Debug and Release, including missing-file and malformed-key defaults.

**Follow-up in 0.8.1.** Plasma Wayland reports a compositor-initiated minimize to SDL as window occlusion. ProcGlass now stops rendering on occlusion and refreshes the full history on exposure. On KWin 6.8.4 a four-second live capture submitted zero frames while minimized and 240 after restoration. Median minimized process CPU fell from 7.68% to 1.25% of one logical core across three eight-second Release measurements per version. The native tray check covers compositor minimize/restore and close/reopen with live and replay data on Wayland and Xwayland. A separate Wayland check preserved a pinned timestamp. All 23 tests passed in both Clang presets.

### R-032 · Chart used VRAM for the selected GPU

Add a **VRAM** graph directly below GPU. Show device-reported used video memory in bytes with readable units and the adapter’s reported capacity where available. In the default layout, switching the R-030 GPU selector updates both graphs and their historical readouts at the same instant. Record the driver’s definition of used memory. On integrated GPUs distinguish dedicated VRAM from shared system memory. A missing counter or suspended adapter leaves a gap.

**Accept when** a two-adapter replay with different capacities and memory profiles shows the correct usage, capacity, hover value and selected-interval peak after switching adapters. Exercise measured zero, missing capacity and missing usage independently. Compare a live reading against the driver on available hardware and record coverage for other backends.

**Capture verified 2026-12-07 in 0.7.4.** Each adapter with VRAM observations owns a bounded ring. At 100 ms it retains up to 144,048 bytes per adapter per snapshot. Tray publication skips the hardware rings. A live RTX 3080 Ti reported 3,049 MiB used of 12,288 MiB, within 1 MiB of the next NVIDIA driver query. The Release probe averaged 8.41 µs of CPU time per utilization-only poll and 60.19 µs with VRAM over 2,000 polls each. Both Clang presets passed all 20 tests. Two-adapter replay and the PCI sysfs fixture cover distinct capacities, measured zero, suspended devices, shared-memory counters, independently missing fields, interval boundary peaks and gaps when plotting. Physical AMD and multi-adapter systems were unavailable.

**Completed 2026-12-07 in 0.7.5.** VRAM follows GPU and uses the same adapter selector. In native Plasma replay a 9.413–10.413 s selection showed 0 B used of 512 MiB on the integrated adapter and 6 GiB used of 12 GiB on the discrete adapter. The interval inspector reported the 6 GiB peak and the selector preserved the pin and zoom. The live RTX 3080 Ti window displayed its used memory and capacity. The interaction test traversed all six chart headings with pointer and keyboard and the four applicable headings with no adapter. All 20 tests passed in both Clang presets.

### R-031 · Rename Memory to RAM and place GPU directly below it

Use **RAM** for the system-memory graph in the overview, resource selector and interval inspector. Keep used RAM as its primary series. The default order becomes CPU, RAM, GPU, Disk, Network. R-032 inserts VRAM immediately after GPU. Resource selection, arrow-key navigation, hover and interval comparisons must follow the displayed row even when a machine has no GPU or the user later reorders graphs.

**Accept when** a fresh live and replay layout shows the intended order, and clicking or keyboard-selecting RAM, GPU or Disk opens measurements for that resource at the same pin. Check the layout with and without a detected GPU.

**Completed 2026-12-07 in 0.7.3.** Fresh live and two-adapter replay windows on a 1440 × 900 Plasma Wayland output showed CPU, RAM, GPU, Disk and Network. Arrow navigation visited each resource in both directions while preserving the selected interval (0.298–1.298 s live and 0.427–1.427 s replay). The ImGui interaction fixture also clicked each painted heading and checked keyboard selection with and without a detected adapter. All 20 CTests passed in both Clang Debug and Release.


### R-030 · Add a GPU utilization graph with an adapter selector

Show one GPU row in the hardware timeline. Capture each detected adapter independently so the selector can switch the entire visible history, hover reading and interval summary while keeping the same zoom and pin. Use the driver-reported utilization percentage on a fixed 0–100% axis. Preserve measured zero and leave gaps across missing readings or suspend. R-012 owns the separate question of per-workload GPU attribution.

**Accept when** a live supported adapter shows device-wide usage, a two-adapter replay switches between distinct histories at the same instant, and summaries and comparison intervals follow the selector. Verify single-adapter, missing-counter and suspended-device behavior. Keep the CPU tray and existing disk selection semantics.

**Collection verified in 0.7.1.** Linux discovers up to 16 PCI graphics adapters at startup in bus-address order. NVIDIA uses the installed driver’s optional NVML library. Drivers exposing `gpu_busy_percent` use sysfs. The closed-window recorder retains the readings at hardware cadence. Each hardware interval adds 16 bytes, or 48,016 bytes in a full 3,001-slot ring. A live RTX 3080 Ti returned 16–34% during ten 100 ms polls. A Release probe measured 12.6 µs of CPU time per GPU poll over 2,000 reads on that host. Both Clang presets passed all 20 tests. The sysfs fixture checks distinct adapters, identical model labels, measured idle, suspend, invalid readings and an unsupported device.

**Completed in 0.7.2.** One GPU row shows the selected adapter on a fixed 0–100% axis. Selecting another adapter changes the graph, hover, sampled mean and peak for the existing time range. The selector appears when multiple adapters were discovered. A single RTX 3080 Ti showed live utilization in nested Plasma Wayland. In two-adapter replay, the same pinned 9.620–10.620 s interval showed 0% on the integrated GPU and 92% on the discrete GPU. The graph and summary switched together, preserving zoom and selection. A second keyboard run enabled the previous-interval comparison and recovered the selected adapter and range after tray reactivation. Both Clang Debug and Release passed all 20 tests. The plot and summary fixtures verify independent gaps, measured idle and time-weighted coverage. AMD sysfs and multiple adapters were exercised with fixtures. Physical AMD and multi-GPU systems were unavailable.


### R-029 · Design and implement an OLED dark theme from an ImageGen concept

Use ImageGen to produce a high-fidelity ProcGlass concept before implementing the visual redesign. Show the real hardware overview and Settings dialog, including the title-bar controls, fixed legend positions and stacked CPU option from R-023 through R-028. Keep the concept in the project as the visual reference. Use deep black for large surfaces, subtle tonal separation, legible secondary text and restrained accents that distinguish measurements, pressure, selection and focus.

Translate the concept into shared colors and layout measurements for the whole UI. Cover typography, chart grids and fills, inspectors, workload tracks, tables, dialogs, sliders, checkboxes, menus, tooltips and window controls. Define consistent outer insets, row gaps, baseline alignment, hit padding and icon offsets. Use the existing Inter and Hack fonts and carry the spacing through both UI and font scaling. Apply the OLED palette in Dark mode and when System resolves to dark. Keep Light mode usable with the revised components.

**Accept when** live and replay screenshots of the overview, an inspected workload and Settings can be compared with the concept at normal and fractional scale. Check narrow and wide layouts, text contrast, graph gaps, selected and disabled states, keyboard focus, and both animation modes. Look for clipped content, uneven gutters, crowded hit targets and unnecessarily bright surfaces. Record the display and scaling used for review, including whether a physical OLED panel was available.

**Concept generated 2026-12-07.** The [ImageGen reference](design/oled-concept.png) pairs a hardware overview with its Settings dialog. Adopt the inset header, aligned chart and legend columns, charcoal separators, teal primary traces, lavender secondary traces and amber pressure. The illustrative readings and comparison series in the concept do not define new metrics. The implemented sliders, source measurements and 100 ms default remain authoritative.

**Palette verified 2026-12-07 in 0.6.17.** The desktop uses charcoal window and popup surfaces, near-black plotting areas, teal primary measurements, lavender secondary measurements, amber pressure and a pale aqua focus outline. Light mode has its own surface and ink values. Shared padding, cell spacing, control borders, rounding and hit padding scale with the layout. The appearance fixture checks normal and muted text at 4.5:1 or better on window, popup, control, selected, hover and active backgrounds in both palettes. Both Clang presets passed all 19 tests. The two themes were also rendered in a native Plasma Wayland replay. Responsive chart and Settings layouts and the final visual review remain open.

**Settings verified 2026-12-07 in 0.6.18.** The modal aligns labels and controls in two columns and gives sliders their own line at narrower widths. A held scale slider keeps its track under the pointer while the rest of the window previews the new scale. In nested Plasma Wayland, a pointer edit selected 110% UI with font scale still at 100%. Settings opened and closed by keyboard at window sizes of 900 × 700 and 370 × 540 at 100% desktop scale and 700 × 440 at 150%. Both Clang presets passed all 19 tests, including a stationary-pointer regression and the close target at all nine combinations of 75%, 100% and 200% UI and font scales.

**Charts verified 2026-12-07 in 0.6.19.** Wide views align a resource and its headline reading on the left, the shared time axis in the middle and a fixed legend on the right. Disk and network headlines combine the two transfer directions. Narrow views move the legend above a full-width plot. Hardware and inspected workloads use the same measured bounds for rendering, hover, selection, zoom and pan. The initial window is 900 × 600. Both Clang presets passed all 19 tests. A native Wayland replay selected a compiler worker, retained its interval on a switch to Light mode and on a move to 150% desktop scale. Live workload mode retained its selected job through the same checks. A separate startup-boundary check exposed a pinned viewport jumping forward on an older-directed drag while its first 30 seconds were still filling.

**Completed 2026-12-07 in 0.7.0.** The visual review used a 1440 × 900 virtual KDE Plasma Wayland output at 100% and 150%. The screenshots pair live capture and deterministic replay with the concept, including the overview, an inspected job or compiler worker, and Settings. A 450-logical-pixel window at 150% switched to full-width plots with wrapped legends. Keyboard focus, selected ranges and worker identity remained visible in both palettes. The capture gap produced an empty stack and an unavailable-reading tooltip. With motion off, closing Settings was immediate and a held middle drag reversed directly. The modal blocked the underlying title-bar close action. No physical OLED panel was available for checking black level or brightness. [Live captures](design/oled-live.webp) · [Replay captures](design/oled-replay.webp) · [ImageGen concept](design/oled-concept.png)

**Release verification.** Both Clang Debug and Release passed all 19 CTests. The contrast fixture covers text on selected, hovered and pressed controls in both palettes. The interaction fixture selects a timestamp using the actual wide plot bounds and switches resource from the identity column without moving the pin. This release completes R-023 through R-029.


### R-028 · Add a custom title bar with native window actions

Give the main window a ProcGlass-drawn title bar with app identity and distinct minimize, maximize/restore and close buttons. Use SDL and compositor window actions for movement, edge resizing and window state. Keep interactive controls out of the draggable region. Reflect state changes initiated by Plasma, including maximizing by double-click or window-manager shortcut. Route close through the existing tray-aware close path.

**Accept when** dragging, resizing, minimizing, maximizing, restoring and closing work in a native Plasma Wayland session. Check tiled, restored and maximized geometry, fractional scaling, hit targets, keyboard access and hover/focus feedback. Closing to the tray and reopening must preserve capture and selection. Check the X11 backend where available and record any backend-specific limits.

**Completed 2026-12-07 in 0.6.16.** The client-drawn bar uses SDL window actions and resize hit tests. Caption drags use the initiating seat’s Wayland serial or the X11 window-manager move request. F10 focuses the three controls. In nested Plasma, native Wayland and SDL’s X11 backend under XWayland both passed drag, corner resize, double-click, Meta+Page Up, half-width tiling, keyboard maximize, minimize, restore and close. Minimized Wayland capture advanced 1.1 seconds with zero frame submissions. Closing and reactivating the panel item preserved the selected interval, and closing with no session bus exited normally. At 150%, Wayland scaled the buttons with the display. This XWayland setup reported 100% to SDL and drew smaller controls, whose actual hit targets were verified. A standalone Xorg session was not exercised. Both Clang presets passed all 19 tests, including button geometry at 100%, 150% and 200%.

### R-023 · Toggle a stacked per-core CPU history in Settings

Add a **Stack CPU by core** checkbox to Settings. Start with the existing aggregate CPU row. When checked, draw one band per Linux logical CPU (`cpuN` in `/proc/stat`) on the same timeline. The stack height represents busy time as a percentage of total machine capacity. On a four-CPU machine, one fully busy CPU occupies about 25% of the chart. Identify each CPU and its own utilization on hover. Keep the CPU pressure band separate. Use stable CPU IDs across hotplug and leave missing intervals visible as gaps. R-014 remains the exploration of a separate grid view.

**Accept when** replay distinguishes one saturated CPU from four CPUs at 25% each, even though both have the same aggregate load. When zooming out, retain a measured stack at a peak timestamp so peaks from different instants cannot add up to a fictitious total. Verify switching views with a pinned interval, a CPU going offline and returning, and the five-minute history bound. Record collection, memory and redraw cost at 100 ms with a representative high CPU count.

**History verified 2026-12-07 in 0.6.12.** The portable ring keeps simultaneous utilization rows, stable CPU numbers and explicit offline values. An independent snapshot copies newly published rows and clips the oldest interval as retention advances. The focused fixture covers equal-total distributions, a sparse CPU set, growth, delayed publication after wraparound, missing time and five-minute retention. Both Clang presets passed all 18 tests. A Release microbenchmark with 256 CPUs and a full five-minute ring took 0.26–0.31 µs of thread CPU time per append, eviction and synchronized read over 100,000 iterations. Each populated ring used 864,288 bytes of frame and utilization storage. Linux input, display and end-to-end costs remain to be verified.

**Linux capture verified 2026-12-07 in 0.6.13.** The worker reads aggregate and logical counters in one pass through the CPU rows of `/proc/stat`. Missing, newly online, reset or unreadable counters leave a gap until the next complete pair of observations. Closing the window keeps collection active and skips publishing the stack to the tray reader. A live probe recovered eight consecutive 100 ms rows for all 12 host CPUs after a tray-only read. Both Clang presets passed all 18 tests, including malformed and sparse input, chunk boundaries, offline/return and delayed readers. In three Release runs of 2,000 reads, thread CPU time was 11.7–12.3 µs per aggregate-only read before the change and 13.5–14.6 µs for all 12 CPUs afterward. A cached 256-CPU stat fixture took 39–40 µs per read. Replay, stacked rendering and native interaction remain open.

**Replay verified 2026-12-07 in 0.6.14.** At eight seconds only CPU 0 is busy. At twenty seconds all four CPUs run at 25%. Both intervals consume one core-second per second and have exactly 25% aggregate utilization. The replay derives aggregate counters from its logical counters at every cadence and preserves the sixteenth-second gap. Stored half-percentage-point increments represent both distributions exactly. The Linux hardware capture test checks the actual 100 ms fixture and both Clang presets passed all 18 tests.

**Completed 2026-12-07 in 0.6.15.** Settings switches the CPU row between aggregate and stacked views, with a crossfade when motion is enabled. Buckets keep the entire measurement with the highest machine utilization and stop at gaps. Hover reports its original time bounds and per-CPU percentages. Native Plasma Wayland replay showed CPU 0 at 100% in the eight-second interval, four CPUs at 25% in the twenty-second interval, and a missing observation at fifteen seconds. Both toggles preserved the pinned one-second selection. Both Clang presets passed all 18 tests. A 900 × 700 Release ImGui benchmark used 256 synthetic CPUs changing every 100 ms, five minutes of history and six redraws per sample. Over three runs of 300 frames, CPU frame preparation took 0.145–0.199 ms in aggregate mode and 1.797–2.027 ms in stacked mode, excluding GPU submission. The opt-in stacked frame emitted 170,524 vertices in this dense fixture. Tray-only mode does no chart preparation.

### R-027 · Deliver a sharp application icon at desktop display sizes

Replace the single 32 × 32 static window icon with artwork that resolves cleanly at both small and high-DPI sizes. Retain the recognizable lens and trace. Derive appropriately sized representations from a scalable or high-resolution master and supply them to SDL and desktop integration wherever the application icon is displayed. The panel's live CPU history remains a distinct graphic.

**Accept when** the mark reads clearly at 16–32 logical pixels and has smooth edges at task-switcher size. Inspect the actual Plasma window or title bar, task switcher and launcher at 100%, 150% and 200% where supported. Verify which asset the shell selects and check installation or lookup paths so a sharp source cannot silently fall back to the old bitmap.

**Completed 2026-12-07 in 0.6.11.** The installed launcher resolves the scalable lens and pulse under the same desktop ID as the Wayland window. A staged Release install was inspected in Plasma at 100%, 150% and 200% in the window decoration, Alt+Tab switcher and KRunner Applications result. A 16-pixel Wayland base blurred in the switcher even with larger buffers present. Repeating the screenshots with a 128-pixel base and a 256-pixel alternate produced smooth contours at all three scales. The Wayland protocol trace confirmed both buffers, KDE’s icon finder resolved the installed SVG, and XWayland exposed a 256 × 256 window icon. Both Clang presets passed all 17 tests and the desktop entry passed validation.

### R-025 · Give chart labels stable positions and show throughput per second

Reserve aligned slots for chart headings, series labels, values, units and scale bounds across hardware and workload plots. Size the layout from the available width, font metrics and supported formats. A changing number or unit must not move its label, a neighboring series or the plot itself. Choose compact or wrapped layouts on resize or scale changes. Keep Hack for numeric readouts.

Use actual elapsed sample time to normalize disk and network counter deltas to rates. Apply the same unit conventions to legends, axes and hover readings. Memory occupancy stays in bytes, CPU utilization in percent and selected-interval transfer totals in bytes. Hardware capture already produces bytes per second, so check the presentation path for double conversion.

**Accept when** switching among `n/a`, zero, multi-digit values and KiB/s or MiB/s leaves label and plot positions fixed at each tested width. A fixture transferring 1 MiB in 100 ms, 10 MiB in one second or 100 MiB in ten seconds must show 10 MiB/s in every case. Exercise a narrow window and independent UI and font scaling.

**Completed 2026-12-07 in 0.6.10.** Hardware and workload legends share fixed label, numeric and unit columns and wrap according to width and font metrics. The Linux capture fixture produced exactly 10 MiB/s for disk and network at all three intervals. The ImGui fixture checked rendered label and unit positions for missing, zero, KiB/s and MiB/s readings at three widths and independent scales. In native Plasma replay, the disk Read and network Receive and Transmit labels stayed at the same screenshot coordinates through a burst. The 430-pixel window wrapped the pressure legend onto its own line. Both Clang presets passed all 17 tests.

### R-026 · Pan the shared timeline with a middle-button drag

Press and hold the middle mouse button over a hardware or workload plot to grab its time axis. Dragging right reveals older data, and dragging left reveals newer data. Keep the grabbed timestamp under the pointer at the current zoom, including during rapid reversals. The first movement leaves live following. Clamp at the retained bounds and use the existing follow-live behavior at the newest edge. Direct manipulation should track the pointer in both animation modes.

**Accept when** all synchronized rows move together at short and long zoom spans and a stationary middle click leaves the viewport alone. Verify dragging across a plot boundary, release outside the plot, focus loss and window hide. Preserve any pin, selected interval and workload identity. Exercise left-drag selection, wheel panning and Ctrl+wheel zoom after release.

**Completed 2026-12-07 in 0.6.9.** Native Plasma Wayland replay verified a stationary middle click, a one-second hardware viewport, immediate direction reversal, and release outside the plot. A 100-pixel middle drag on a workload track moved its range by 113 ms and preserved the selected worker and interval. Minimizing or closing during a grab and reopening left no active drag. Left selection, wheel pan and Ctrl+wheel zoom worked after release. The ImGui fixture also exercised 30-second panning in both motion modes. Both Clang presets passed all 17 tests.

**Startup boundary verified in 0.7.0.** A pinned partial viewport keeps its original leading blank time when the user drags toward older data. The same grab can move toward available newer data and reverse to its starting position. A Plasma replay started the gesture during the first 30 seconds, with motion disabled, and kept the selected interval pinned throughout. The timeline fixture also checks the bound as capture advances.

### R-024 · Close Settings from an X in the dialog header

Replace the footer **Close** button with a single X at the top right of the Settings dialog. Align it with the title, give it a comfortably sized hit target, a **Close settings** tooltip and visible keyboard focus. Route the X and Escape through the existing close transition and restore focus to the Settings gear.

**Accept when** pointer activation, keyboard activation and Escape dismiss only the dialog. Check both animation modes and the supported UI and font scale limits. The X stays inside the header and the dialog ends after its last setting.

**Completed 2026-12-07 in 0.6.8.** In nested Plasma Wayland, a pointer click and keyboard activation of the header X, and Escape, dismissed Settings and restored gear focus. Pointer dismissal also passed with motion disabled. The ImGui interaction test activated the header at all four combinations of 75% and 200% UI and font scale. Both Clang presets passed all 17 tests.

### R-022 · Set the hardware sampling interval in Settings

Use a session-wide slider with 19 positions. Start at 0.1 seconds, offer tenths of a second through 1.0, then whole seconds through 10. Apply changes to hardware and tray sampling while the recorder runs. Preserve recorded timestamps and selections, keep sampling after closing to the tray, and keep optional process and service scans on their independent four-second cadence. Check both endpoints, the step at one second, time-weighted readings and the five-minute hardware history at the fastest setting.

**Capture model.** All 17 Clang Debug tests passed, including a 3,000-interval hardware history at 100 ms and valid ten-second observations followed by a late-sample gap.

**Live recorder.** One boot-clock timer wakes at the earliest hardware or workload deadline. A settings change interrupts the wait. The Debug suite passed all 17 tests, including the ten-second hardware schedule with workload-only deadlines at four and eight seconds and switching the live worker to 100 ms.

**Completed 2026-12-07 in 0.6.4.** Hardware polling and tray updates follow the Settings slider for the session, including after closing and reopening the window. Replay follows the same hardware and workload deadlines. Both Clang presets passed all 17 tests. In nested Plasma Wayland, pointer input in live workload mode and keyboard input in replay reached all 19 stops. At the ten-second setting, consecutive live hardware readings were 6.133 and 16.133 s into capture, while process and service observations landed at 12.017, 16.014 and 20.010 s. At 100 ms, capture continued in the tray with a flat window submission count.

**0.6.5 default.** In nested Plasma Wayland, a fresh live session and a replay session both opened Settings at 0.1 s and showed a median hardware interval of 100 ms. Workload observations remained four seconds apart. All 17 tests passed in both Clang presets.

**0.6.6 live redraw fix.** Continuous pointer input could starve recorder notifications in the main window. On nested Plasma Wayland, five seconds of pointer motion across a live chart at the default interval yielded 10 fresh readings before the fix and all 50 afterward. The longest interval between frame submissions showing new readings fell from 1,084 ms to 116 ms. With a stationary pointer, both runs showed all 60 readings over six seconds. The `app.wayland-events` regression exercises simultaneous display and recorder readiness. Both Clang presets passed all 17 tests.

### R-020 · Control all visual transitions with one animation checkbox

**Depends on** R-017. **Area** Motion and desktop rendering.

Add a single **Animate transitions** checkbox to Settings, enabled by default. Every ProcGlass-drawn transition between visual states uses this preference, including zoom, opening or closing a dialog, switching themes or views, and expanding a contributor. Enabled transitions ease to their destination. Disabled transitions show their final state on the first redraw. Animate presentation while preserving recorded values, timestamps and gaps.

**Accept when** the same actions reach the same final viewport, selection and keyboard focus in both modes. Turn the checkbox off during an active transition and verify that it settles immediately. Exercise a zoom reversal and a dialog open/close in quick succession. Request animation frames only while a visible transition is active. Check frame diagnostics after it settles and verify zero hidden-window submissions.

**Completed 2026-12-07.** The session-wide preference defaults to on. The desktop uses a 160 ms cubic ease-out for chart navigation, dialog visibility, theme colors, scale changes and inspector transitions. Capture values, timestamps and workload identities stay in history coordinates. Independent clock tests cover retargeting from a displayed state, a gap and peak through intermediate zoom frames, and settling an interrupted transition on the first redraw.

On Arch Linux with a nested Plasma Wayland session and native compositor input, a quick Escape reversed the opening Settings dialog and returned focus to its gear. Disabling motion during a theme change cleared active motion on the first submitted frame with the checkbox off. The same notch reached 25.227 s in both modes. Reopening the contributor detail showed the same worker and 7.999–8.999 s selection in 11 submitted frames with easing and one with instant changes. No animation redraw occurred during a settled 400 ms pause between samples. Hiding during an active zoom held the submission count at 181 across two sampling intervals and released the renderer. All 17 Clang Debug and Release tests and all nine GCC headless tests passed. R-016 and R-020 complete the timeline interaction and motion group in version 0.6.0.

**0.6.7 live following and scrolling.** With motion enabled, reveal each measured interval progressively on the shared time axis. A pin freezes the displayed position. Wheel and touchpad pans accumulate fractional travel and reverse from the current view. At a stationary pointer in a 900 × 700 nested Plasma Wayland window, four seconds on the default 30-second live view produced 40 samples in both Release runs. The previous build submitted 40 frames. The new build submitted 240 with a median timeline advance of 16 ms. Process CPU in those traced runs rose from 55 to 103 ms per wall second. The new build slowed redraws at wider zoom levels, followed a native wheel reversal, submitted one frame per sample with motion off, and kept capturing with zero hidden submissions. All 17 tests passed in both Clang presets.

### R-016 · Zoom the shared timeline smoothly with Ctrl+Scroll

**Depends on** R-004, R-009, R-010. **Area** Timeline interaction.

Over a hardware or workload plot, Ctrl+scroll up zooms in and Ctrl+scroll down zooms out. Accept arbitrary visible durations between one second and five minutes at the timeline's timestamp precision. A gesture can settle at 12.375 seconds. Apply fractional scroll deltas proportionally throughout the range. With **Animate transitions** enabled (R-020), ease from the displayed viewport to the target over time. Further input, including a direction reversal, retargets from the currently displayed viewport. With the checkbox off, apply the same target immediately.

Keep the capture time under the pointer at the same horizontal position on every frame across all tracks, clamping at history boundaries. Zooming into past activity pauses live following. **Follow live** resumes at the chosen zoom. Plain scrolling keeps its existing behavior. With the timeline focused, **Z** switches between the 30-second and five-minute presets.

**Accept when** fractional input produces distinct settled durations within the same whole second. With a deterministic clock, one wheel notch produces intermediate eased viewports and settles at the same target as instant mode. Reverse direction mid-animation over an off-center replay peak and verify its screen position, the pin and the selection through new samples. Check wheel and touchpad input, a recording gap and both limits on Plasma. Ctrl+Scroll over a plot consumes the gesture so the window stays in place.

**Viewport model verified 2026-12-07.** The Debug preset passed all 17 tests. A deterministic clock exercised intermediate and reversed gestures at a 27% anchor, new samples during a pinned selection, cumulative notches, retained-history limits, and settled spans of 12.375 and 12.411 seconds. Repeated deltas smaller than a single millisecond also accumulate in both motion modes.

**Desktop verification 2026-12-07.** All 17 Clang Debug and Release tests passed. On native Plasma Wayland, a discrete notch took a 30.000 s hardware plot through intermediate spans to 25.227 s. Continuous-axis input produced 29.331 and 29.279 s on the selected CMake worker. The off-center capture point remained within 5 ms across 39 submitted frames including a rapid reversal, with the same worker and interval. A regression test covers reversing with blank startup time visible. Replay showed the CPU gap during zoom, both 1 s and 5 min limits, both presets, unmodified scrolling and resumption of live following at the custom span.

**Header update, 0.6.1.** Removed the history preset buttons. In a nested Plasma Wayland replay, **Z** reached both presets, Ctrl+scroll zoomed at the pointer, and **Follow live** and Settings remained accessible. All 17 tests passed in both Clang presets.

### R-019 · Add independent global UI and font scale sliders

**Depends on** R-017, R-018. **Area** Desktop layout and accessibility.

Add **UI scale** and **Font scale** sliders to Settings. Show their current percentages and use 100% for the desktop-derived defaults. UI scale changes the whole layout, including its type. Font scale applies an additional multiplier to both font families, with controls and rows accommodating the resulting text size. Apply changes live across the app, including the dialog and custom-drawn charts.

**Accept when** each slider works by pointer and keyboard, alone and in combination. At 125% UI scale and 120% font scale, text is 150% of the desktop-derived size and layout spacing is 125%. Repeat on a 150% Plasma display to catch double scaling. Check text clipping, chart hit testing and the ability to reach both sliders in a narrow window. Returning both sliders to 100% restores the original layout.

**Completed 2026-12-07.** Two live 75–200% sliders control layout and text across the desktop. UI scale multiplies desktop-derived spacing and font size. Font scale applies to both typefaces. In a 460-pixel-wide Plasma window at 100% and 150%, both controls remained reachable. Keyboard edits and pointer drags changed the values independently. At 125% UI and 120% font scale the chart wrapped its legends, and clicking the scaled memory plot selected the expected row and capture time. Restoring both sliders to 100% restored the original sizes. The appearance test checks 1.25× spacing and 1.50× type relative to the desktop, including fractional desktop density. All 17 Clang Debug and Release CTests passed. R-017 through R-019 form the desktop settings and typography group in version 0.5.0.

### R-018 · Use bundled Inter and Hack throughout the desktop UI

**Depends on** R-010. **Area** Typography and desktop dependencies.

Import pinned Inter and Hack font assets through the project's offline dependency workflow and ship the corresponding license notices. Use Inter for interface text, including controls, headings, dialogs and explanatory labels. Use Hack for aligned measurements, timestamps, axis values, PIDs and command lines. Apply the same roles to custom-drawn charts, inspectors, lists and tooltips. Load the fonts when the desktop renderer needs them.

**Accept when** a build with both assets present configures offline and displays both families on a system where neither is installed. Inspect both themes at normal and fractional display scale. Verify that changing digits stay aligned, units and glyphs are legible, and both fonts render correctly after closing to the tray and reopening.

**Completed 2026-12-07.** Inter 4.1 and Hack 3.003 are pinned submodules. Their compressed faces are embedded in the executable and loaded on renderer creation. The build carries both upstream notices. A fresh Clang Release configure and build succeeded with networking disabled. Both preset suites passed all 17 CTests. The typography test verifies proportional interface text, equal-width technical text, and recreation of the atlas. A native Plasma run used an empty fontconfig inventory. Light and dark captures at 100% and 150% showed Inter controls and Hack readings, axis values, and worker PIDs. Closing and reopening recreated both faces with the same worker and interval. [Pinned sources and notices](DEPENDENCIES.md)

### R-017 · Open a dedicated Settings dialog from the top-right gear

**Depends on** R-010. **Area** Desktop settings and navigation.

Place a keyboard-focusable gear with the accessible name and tooltip **Settings** at the top right of the main window's content area. Move application preferences into the dialog, starting with the existing System, Light and Dark theme selector. Keep inspection actions such as selecting a range and following live data next to the charts. The dialog owns the controls for subsequent preferences in R-019 and R-020.

**Accept when** the gear is reachable by pointer and keyboard in a narrow window at 100% and 150% Plasma scale. Open it from a pinned workload, change the theme, and close with Escape. The dialog closes, the main window stays open, and focus returns to the gear with the same workload and time range selected. Reopening the dialog reflects the active theme, including a change made with Ctrl+T.

**Completed 2026-12-07.** A named Settings gear opens a modal dialog containing the theme selector. In a 460-logical-pixel-wide window on native Plasma Wayland, both keyboard and pointer opened Settings at 100% and 150%. Choosing Light by keyboard applied it immediately. Reopening after Ctrl+T showed Dark. Escape returned focus to the gear and kept the 7.999–8.999 s selection, CMake job and compiler worker across all four dialog visits. All 16 Clang Debug and Release CTests passed.

### R-021 · Show used RAM as the primary Memory chart series

**Depends on** R-006, R-007. **Area** Linux memory telemetry and presentation.

Lead the machine Memory row with **Used RAM**. Define it on Linux as `MemTotal - MemAvailable` from the same observation in `/proc/meminfo`, expressed in bytes. Label the primary trace, hover reading and interval summary consistently. Compute used RAM per observation before reducing it to a peak or a start/end change. Keep available RAM identifiable in interval details, and label anonymous resident pages and per-process RSS separately.

**Accept when** a replay with 16 GiB total and available RAM falling from 10 GiB to 7 GiB shows used RAM rising from 6 GiB to 9 GiB. Hover and the interval inspector agree on a 9 GiB peak and a +3 GiB change. Verify the live chart against the corresponding kernel readings. Missing inputs or an available value above total leave a gap in the used series.

**Completed 2026-12-07.** Used RAM is calculated separately for each pair of total and available readings, including the end of a selected interval. In the native Plasma Wayland replay, the 2.999–7.999 s selection showed 6.0 GiB at the start, 9.0 GiB at the peak and end, and a 3.0 GiB increase. Hover at 5.482 s showed 9.0 GiB. The live chart showed 9.1 GiB while its traced kernel reads yielded 9.07–9.08 GiB before display rounding. The capture test covers missing and inconsistent inputs. All 16 Clang Debug and Release CTests passed.

### R-010 · Make the desktop view usable across scale and appearance changes

**Depends on** R-004. **Area** UI and platform.

Provide semantic light/dark colors for surfaces, text, grid, focus, selection, and resource series. Prefer the system appearance with an explicit override. Keep color meanings stable across hardware and workload views, including measurement gaps. Define keyboard equivalents for time selection, pinning and zoom. Treat the window icon, title bar, and dynamic panel graph as distinct surfaces.

**Accept when** switching theme preserves the selection and focus, keyboard-only inspection works, and text, graphs, and the tray remain legible on the reference Plasma desktop at multiple scales. Check real window-manager drag, snapping, maximize/restore, system menu, and close-to-tray. Revisit an app-drawn caption only if header controls justify the native integration work.

**Native input observation, 2026-12-07.** In one isolated Wayland run the first movement of a newly attached virtual pointer produced a frame on the next sample, about 916 ms later. With the pointer already over the plot, movement produced a frame in 3.8 ms and the drag survived reopening. A later run reproduced the delay on entry at 150% (810 ms). The compositor timestamped keyboard transitions separately while ProcGlass sometimes delivered several together on the next sample.

**Desktop appearance and inspection, 2026-12-07.** The system color scheme and session overrides apply to hardware and workload traces, focus, selection, and missing observations. The standard title bar has its own static icon. The dynamic panel graph keeps its fixed CPU scale. F6 focuses the plots. Keyboard commands cover pinning, moving and extending a selection, zoom, panning and following live. A ranked job opens with the member selector focused. Backspace returns focus to the selected contributor. [Keyboard controls](../README.md#what-runs-today)

**Verification.** All 15 Clang Debug and Release CTests passed, including semantic trace contrast, selection and keyboard focus. On native Plasma Wayland, a keyboard-only replay inspection opened the CMake invocation, expanded its compiler siblings, selected PID 101 and returned to the ranked list. Changing the appearance preserved the selected range and worker. The compositor handled caption drag, edge snapping, maximize and restore, the system menu, and close-to-tray. At 100% and 150%, light and dark panel captures showed the CPU graph. A half-width window at 150% exposed clipped labels. The corrected layout wraps the theme control, hardware legends and member lifespan. A post-implementation comparison of display-scale handling prompted a test for a temporarily unavailable density reading. ProcGlass retains the last valid scale.

**Completed 2026-12-07.** ProcGlass now checks for queued Wayland input before sleeping and participates in the display's synchronized read. The `app.wayland-events` regression test delivers a queued reply with an empty socket, checks an idle iteration, and detects disconnection. On KWin 6.8.4 with the native SDL Wayland backend, entering the plot produced a frame in 1.11 ms at 100% and 1.04–1.25 ms across three entries at 150%. All four occurred between samples. Changing the Plasma color scheme preserved keyboard focus, the 7.999–8.999 s range, and the selected job and worker. The hidden window submitted zero frames while capture advanced five seconds. Reopening restored the range, worker and plot focus. KWin reopened the tiled window at its restored width.

**Release checks.** All 16 Clang Debug and Release CTests and all nine GCC headless tests passed. The native tray lifecycle smoke passed with live and replay data on Wayland and with replay under Xwayland. The default live monitor remained within the cold and hidden tray budgets. Physical multi-monitor transitions and standalone X11 remain open platform checks in R-015. [Background measurement](performance/cpu-baseline.md#wayland-input-qualification)

### R-009 · Expand a resource into contributors and synchronized workload tracks

**Depends on** R-006, R-007, R-008. **Area** Presentation.

Selecting a resource and interval reveals how its work was distributed before opening any process lane. Let the user follow a dominant branch or inspect a diffuse workload. Rank by the selected resource’s interval contribution. Keep rows stable while scrubbing. Repeated observed siblings within one job can collapse into a row and expand to individual observations. Keep history gaps and unattributed work visible.

Opening a workload shows the available CPU, storage, memory and GPU measures aligned in time. Encode magnitude with a continuous trace, gauge, or timed span suited to each measure. Render sampled workers at observed resolution. Give each row its unit and distinguish workload activity from machine-wide context.

**Accept when** a fixture with one dominant job and another with twenty near-equal contributors are both readable without expanding twenty rows. Changing from CPU to disk updates the ranking for the same selection. An expanding or exiting process and a fresh sample leave the user’s selected lane and cursor stable.

**Interval ranking, 2026-12-07.** Live workload capture and desktop replay rank CPU by observed invocation in core-seconds, disk by service or scope in selected-device bytes, and observed process RSS by its time-weighted contribution. The first five rows and the combined remainder are visible without expanding the list. Complete machine coverage permits an explicit unattributed residual or measurement excess. Rankings stay on the last completed selection during a drag. In the 20-job replay, the first 20 seconds favor one build on CPU and another scope on disk. The next 20 seconds share CPU evenly. A fixed half-core input ranked 2.4 core-seconds for the build in an eight-second selection, 3.16 attributed and 4.0 machine total. A later selection returned 20 equal contributions. All 14 Clang Debug and Release CTests passed. A comparison with a desktop list's identity-based selection confirmed that a rank change must preserve the selected identity.

**Plasma replay check, 2026-12-07.** At 4–8 seconds, the CMake invocation accounted for 1.812 of 2.386 attributed core-seconds. Changing the resource at the same pin placed the second scope first with 73.7 MiB of selected-device transfers. At 24–28 seconds, the five visible rows each showed 5% of attributed CPU and the remaining fifteen together showed 75%. Both distributions were visible in the unexpanded window. The selected capture time survived close-to-tray and reopening on KWin/Xwayland.

**Completed 2026-12-07.** Opening a ranked workload shows its sampled CPU, storage and available RSS on the hardware viewport. Both views share the hover instant, pin and range. Sibling workers with an observed common parent and executable expand into individual PID lifetimes. Job I/O uses the root task counter because summing waited-for children could count their storage twice. Selecting a worker shows its own I/O. Unit tracks use the same exclusive cgroup reduction as the ranking. Blank time spans represent missing observations. The view identifies unavailable GPU counters. R-008 and R-009 complete the workload inspection group in version 0.4.0.

**Verification.** All 14 Clang Debug and Release CTests passed. The replay's third compiler worker was observed at 8 and 12 seconds and was gone at 16 seconds. In an isolated KWin/Xwayland session its selected identity and the 6.490 s pin survived that exit. Hovering the workload plot at 8.661 s drew one cursor across all seven hardware and workload tracks. Clicking there updated the pin, and close/reopen restored it with the same worker. The core fixture checks the four-second rate, partial coverage on first discovery, empty time after exit and selection through subsequent reuse of PID 103. Reviewing a timeline editor's track and key selection checks prompted an explicit cross-lane test. A member from another lane produces no trace. The derived member index and maximum of 76 numeric spans are built only when a workload is opened and reused across cursor movement.

### R-008 · Retain workload identity and historical attribution

**Depends on** R-003, R-005. **Area** Linux process and service collection.

Capture enough identity at observation time to inspect a process after exit. Within a boot, distinguish PID reuse with start time. Preserve observed parentage, executable identity and relevant invocation context when accessible. Use systemd unit or application metadata for names where available. Keep separate invocations under a shared shell distinct. Build a lane from observed ancestry such as `cmake → ninja → clang++`. Use the real executable name for unfamiliar tools. Role dictionaries and compiler-flag classifiers are outside the design.

Measure the cost and coverage of periodic process scans versus cgroup v2 `cpu.stat` and `io.stat`. Aggregate each unit once, accounting for descendants and nested groups. Keep inaccessible counters, reparented children, and workers missed between reads visible as attribution limits. Keep aggregate system counters available even if a process disappears during collection.

**Accept when** two concurrent builds in the same terminal, a standalone compiler, and an unrelated service produce distinct, inspectable histories. Repeat with an unfamiliar executable and simulated PID reuse. Show a completed process under its captured identity and explain a lane’s grouping on demand. Record overhead with attribution enabled and disabled.

**Source comparison, 2026-12-07.** Added bounded process and cgroup v2 readers and a Release measurement probe. The three-run median at 1 Hz was 17.57 CPU ms/s for process identity, invocation and counters, and 4.47 CPU ms/s for cgroup CPU and selected-device I/O. Only the root cgroup exported I/O on this host. Three workers exited between process observations in 128 ms while their scope retained the CPU increment. The Linux fixture covers PID reuse, an unfamiliar executable, inaccessible counters, clipped arguments and nested group identity. All twelve Debug and Release CTests passed. [Measurements and source coverage](performance/attribution.md)

**Retained history, 2026-12-07.** The five-minute archive preserves process lifetimes, observed parentage, invocation arguments and unit paths after exit. A deterministic fixture separates two builds under one terminal session, their workers, an independent compiler and a service. It also checks adoption, PID reuse, clipped arguments and expiration while a slow reader holds an old snapshot. Cgroup CPU and selected-device I/O are reduced to each group's residual after measured descendants, including a missing intermediate counter. A changed disk generation starts a fresh baseline. A comparison with generation-checked resource handles confirmed that a stale selection must expire when its slot is reused. All 13 Clang Debug and Release CTests passed.

**Completed 2026-12-07.** `procglass --workloads` retains four-second observations while the window is closed. The inspector filters historical processes and cgroups by identity and displays the captured invocation, grouping boundary, observed lifespan, CPU, RSS and storage counters. It identifies missed reads, capacity loss and workers that may have exited between scans. The default hardware-only tray measured 1.00 CPU ms/s against 7.96 with attribution, both at six voluntary switches/s before first open. [Measurement conditions and live fixture](performance/attribution.md)

**Verification.** A Release recorder observed two real CMake builds in one pseudo-terminal, each with a Ninja parent and an unfamiliar worker. Ninja created a new process group per worker. The initial implementation split those workers into independent jobs. The corrected boundary preserves the enclosing invocation, and the fixture now reproduces that behavior. After exit, both builds, the standalone compiler and an unrelated user service remained distinct. In an isolated Plasma/KWin session, an Xwayland ProcGlass first opened after the builds finished. Filtering by a worker PID showed its CMake and Ninja ancestors, sampled CPU and original command. Closing and reopening restored the same worker and time. Reviewing how a virtualized desktop list reveals its selection exposed a first-layout scroll issue. The native reopen check passed after restoring the selected row when scroll bounds became available. All 13 Clang Debug and Release CTests passed.

### R-007 · Explain a selected interval and what persisted

**Depends on** R-004, R-006. **Area** History queries and interaction.

Compute summaries appropriate to each metric. A throughput integrates to bytes, CPU time accumulates to core-seconds when available, and a gauge such as resident RAM has a start, peak, end, and net change. Report observed coverage. Offer comparison with the immediately preceding equal-length interval when available. Keep machine-normalized CPU percentage and work measured in core-seconds clearly labeled.

**Accept when** a replay with a short peak, partial overlap, missing baseline, and retained memory produces hand-checkable results. The pin and interval survive new samples and changing the resource in focus. A zoomed-out peak remains discoverable, and zooming into sampled data respects its original resolution.

**Completed 2026-12-07.** The inspector reports CPU work in core-seconds, integrated bytes, peak rates, stall seconds and both RAM gauges' start, peak, end and net change. It identifies partial coverage for each metric in the selected and preceding equal-length windows. Point inspection shows the original sample boundaries. Changing the resource leaves the range intact. R-006 and R-007 complete the hardware inspection group in 0.3.0.

**Verification** All eleven Debug and Release CTests passed. The clipped-range fixture measured 75 bytes, 2.25 core-seconds, 2 of 3 seconds observed, and a 50-byte net resident increase. It exercised an entirely missing baseline, a partial baseline and clipping after eviction. On Plasma/Xwayland the 3.374–14.840 s replay selection showed 180.9 MiB read, 3.075 s stalled, and 26.9 MiB read in the previous window with only 3.374 s observed. Switching to memory exposed a 768 MiB resident increase. The range survived new samples and reopening. Reviewing a timeline editor's separate track and time state prompted a check that zooming from five minutes to 30 seconds brings an older pin into view. The viewport test covers this case.

### R-006 · Give the main window a stable hardware overview

**Depends on** R-003, R-004. **Area** Linux telemetry and UI.

Place CPU, memory, disk, and network on fixed rows sharing a time axis. Give each a meaningful unit and scale. Retain short peaks when compressing history to display pixels. Distinguish available memory from resident usage, reads from writes, and receive from transmit. Make device/interface selection explicit to avoid counting both a disk and its partitions or virtual and physical interfaces together. Use counter deltas from `/proc/diskstats` and per-interface network statistics. Where Linux supplies `/proc/pressure/{cpu,memory,io}`, show how much interval time tasks spent waiting alongside utilization.

**Accept when** a busy disk with little waiting and a lower-throughput disk with I/O stalls are visually distinguishable. Fixtures cover counter reset, unavailable pressure, and device changes. Hover aligns all rows at the same time. Twenty simultaneous workloads still leave the top-level overview readable.

**Progress, 2026-12-07.** Added parsers for a named disk, a named interface, available and anonymous resident memory, and system-wide pressure stall totals. All eight Debug and Release CTests passed. The new hardware-counter fixture covers units, elapsed time, resets, replacement identity, absent pressure and partition exclusion. An ordinary-user probe matched the kernel sector, byte and stall totals on the reference host. The next increment connects these readings to retained history and the fixed rows. [Block accounting](https://docs.kernel.org/block/stat.html) · [Memory fields](https://docs.kernel.org/filesystems/proc.html) · [Interface counters](https://docs.kernel.org/networking/statistics.html) · [Pressure counters](https://docs.kernel.org/accounting/psi.html)

**Resident capture, 2026-12-07.** The worker now retains up to 300 synchronized hardware intervals over five minutes. It copies hardware history to the desktop on open and while visible. An inaccessible or replaced device leaves a gap in its own track. On Arch, live probes read the default whole disk and physical interface, explicit partition and loopback, and deliberately missing devices. All nine Debug and Release CTests passed, including delayed-reader ownership and per-metric coverage. In three eight-second cold-tray runs the new median was 1.13 CPU ms/s, 9.82 MiB RSS, and six voluntary switches/s (CPU-only reference 0.76 ms/s, 9.45 MiB, six switches/s).

**Completed 2026-12-07.** The four rows share one capture-time cursor, viewport and selection. Reads/writes and receive/transmit share their respective row scales. A separate 0–100% band shows system-wide stall time. Peak-per-pixel preparation preserves brief activity when zoomed out. On Xwayland a 780 × 470 replay showed the 64 MiB/s read burst with 1% I/O stalls and the later 2 MiB/s interval with 75% stalls. A capture on the same panel while twenty CPU workers ran retained the same four rows. The live Wayland tray lifecycle check passed.

**Verification** All ten Debug and Release CTests passed. The plot fixture compresses 80 seconds to eight columns, retaining the read peak, stall peak and gap. At higher zoom each measured interval keeps its time bounds. Reviewing a diagnostics view after the initial render identified a missing distinction in the legend: the view now labels unavailable readings and pre-capture cursor positions and shows the scale bounds. Reference budgets and the measured collector increment are recorded above.

### R-005 · Establish the cost of leaving ProcGlass running

**Depends on** R-002 for the initial tray measurement and R-004 for the complete baseline. **Area** Performance and validation.

Use a repeatable Release workload with ProcGlass absent, sampler only, tray only before first open, tray after hiding a rendered window, visible idle, and active scrubbing. Separate timing runs from instrumented diagnostics. Record observation duration, sample cadence, retained history, revision, compiler, host, backend, and repetitions. Include an idle desktop and a parallel build.

**Accept when** results report process CPU time, resident memory, wakeups, frame submissions, GPU activity where measurable, and build duration. Report unavailable counters explicitly. Use measurements to select the tray implementation and set background budgets. Repeat with process attribution and optional collectors as they land. Keep machine-specific performance thresholds out of correctness tests.

**Completed 2026-12-07.** Three rotated Release runs on Plasma Wayland measured all six modes at idle and during a parallel build. The cold tray used 0.76 CPU ms/s, 9.45 MiB RSS and six voluntary context switches/s at the median. Exact scheduler wakeups were unavailable. Releasing the renderer on close reduced median hidden RSS from 163.25 to 20.93 MiB and removed the process from the GPU client list. The readiness-driven tray and numeric background budgets are recorded in the [baseline report](performance/cpu-baseline.md).

**Verification** All seven Debug and Release CTests passed. The native tray check verified continued sampling, zero hidden submissions, and a fresh frame after reopening on Wayland and Xwayland. The 150% Wayland interaction check retained the selected interval across renderer destruction and recreation. A post-implementation review of another desktop's event wait and redraw deadlines confirmed the need to measure visible idle independently from scrubbing. A separate diagnostic build pass counted zero cold/hidden frames, three stationary-window frames and 74 scrubbing frames. Repeat this baseline as attribution and other collectors land.

**Live graph profile, 2026-12-07.** In 0.8.0, a 1200 × 820 Release window followed 30 seconds of live data with six default rows, 100 ms sampling, one peak label and a stationary pointer. On an i7-5820K and RTX 3080 Ti under KWin Wayland at 60 Hz, a backend counter recorded 16 indexed Vulkan draws in each of 480 frames. The median whole frame contained 38,114 vertices, 80,769 indices and 923,818 bytes of geometry. A separate Callgrind run attributed 45.6% of user-space instructions to painting chart series and 22.1% to the ImGui Vulkan draw-data path, predominantly buffer copies. These measurements provide a baseline for refresh-paced chart rendering.

### R-004 · Open, scrub, and pin the CPU timeline

**Depends on** R-002, R-003. **Area** UI and renderer.

Use SDL3, Dear ImGui, and Vulkan via volk. Start with standard window decorations and one hardware row. A shared time cursor reads the CPU track, dragging selects a time range, and clicking pins an instant while collection continues. Show duration, CPU units, and coverage. Keep the selection anchored to capture time as live data arrives. Define what the user sees when selected history expires. Lay out in logical pixels and draw at the framebuffer’s density.

**Accept when** replay and live inputs use the same widget, a user can find a finished build’s CPU burst after opening from the tray, and an intentional recording gap is visible. Exercise hide/restore, resize, fractional scaling, and shutdown. A hidden window submits zero main-window frames. An input event can redraw promptly between sample ticks.

**Completed 2026-12-07.** The 30-second and five-minute views share the same widget for live and replay data. Scrolling moves through retained history. A pin or drag anchors the viewport and selected capture times while sampling continues. An expired selection stays visible with an explanation. The first desktop group, R-002, R-003 and R-004, ships as 0.2.0.

**Verification** All seven Debug and Release CTests passed, including ImGui pointer input, selection during the initial partly filled viewport, and retention expiry. On Plasma/KWin at 150% scale, resized replay windows on native Wayland and Xwayland both preserved a dragged interval across new samples, close-to-tray and reopening. Both recorded zero submissions while hidden. A Wayland pointer move produced a frame in 2.8 ms between ticks. The Xwayland image showed a blank sample between two measured bars. R-003 records the live build-burst check. A post-implementation review of desktop event handling prompted an explicit redraw on display migration alongside scale and pixel-size changes. A physical multi-monitor move remains unverified.

### R-003 · Keep real CPU history while the window is closed

**Depends on** R-001. **Area** Collector and history. The one-shot `--sample` already reads aggregate CPU. Turn that path into a resident producer.

Start with approximately one reading per second and five minutes of in-memory history as tunable prototype values. Derive a reading from the actual monotonic interval. Keep acquisition independent of painting and share the same history with the tray and window. Specify baseline, late sample, suspend/resume, reset, retention, and orderly shutdown behavior. Use owning data at the handoff so the producer can keep sampling while a consumer reads.

Compare the current deque-backed `CpuHistory` with a preallocated circular buffer using the same replay and retention limit. Count steady-state allocations over repeated wraparound. Check that clipped selections and intervals containing gaps produce the same covered duration and weighted mean after eviction. Record the comparison and the storage choice here.

**Storage result, 2026-12-07.** On Arch Linux x86-64, Clang `-O3`, filling 300 slots then running 30,000 append/query pairs counted 1,428 calls to `operator new` with the deque and zero with the preallocated ring. The replay used 750 ms intervals every second, with busy fraction `(sampleIndex % 9) / 8.0`. Each query covered the preceding 3,250 ms through 125 ms into the new sample. Both implementations produced the same total coverage (71,958,000 ms including warm-up) and sum of means (15,147.884253902819). Selected the ring. All three Debug CTests passed, including repeated wraparound and clipped coverage in `core.cpu-history`.

**Accept when** a recorded counter sequence and the equivalent live sequence use the same conversion path. Tests cover gaps, reset, eviction, and a delayed consumer. A burst collected with the window hidden is visible after reopening. Normal collection runs as an ordinary user.

**Completed 2026-12-07.** Live and replay counters now use the same interval conversion. A boot-clock timer wakes an independent collector, which publishes to a preallocated desktop snapshot. A stopped UI can acquire all retained observations on its next read. [Sampling, gaps, retention, and shutdown](architecture/0001-history-and-presentation.md)

**Verification** On Arch Linux, all five Debug CTests passed. `linux.cpu-recorder` exercised a delayed reader, an old snapshot surviving ring reuse, late reads, partial suspend, counter reset, missing data, clipping at the retention boundary, and complete expiration. On Plasma Wayland, `tools/checkPlasmaTray.py --live` verified ordinary-user collection while hidden and reopening. In a separate Xwayland run a parallel build while hidden averaged 55% machine CPU in independent kernel counters. The tray reached 22 of 30 pixels and a capture of the reopened window showed the burst. A post-implementation review of another producer's publication and shutdown path confirmed the reader owns its snapshot and the worker joins before its resources are released.

### R-002 · Prove the Plasma tray and desktop lifecycle

**Depends on** R-001. **Area** Linux desktop. Start here using the deterministic fixture.

Rasterize one CPU history sparkline on the CPU, using a fixed 0–100% scale and a short rolling window. Keep it legible and quiet at panel size. Try the pinned SDL in-memory StatusNotifierItem pixmap path. Define Open, close-to-tray, and explicit Quit behavior. Handle an unavailable or restarted tray host so the program remains reachable.

**Accept when** a real Plasma Wayland panel displays the advancing fixture at normal and fractional scale, activation opens a normally decorated window, hiding/reopening it preserves history, and Quit releases the tray item. A cold tray-only start creates no Vulkan device. Record the backend, menu and activation behavior, and whether X11/Xwayland was exercised. The pinned SDL Unix code can poll with an active tray and can use a finer polling fallback without a usable window. Measure wakeups before and after the first window opens. Evaluate a second user-selected icon only if a separate resource merits persistent panel space. Compare a D-Bus readiness-driven tray adapter if those results compromise idle cost.

**Tray experiment, 2026-12-07.** A Release-linked probe registered the pinned SDL in-memory tray on Plasma Wayland. With one icon update per second, the main thread recorded 4,483 voluntary context switches during five seconds before creating a window, and 102 during five seconds after hiding one. These counts from `getrusage(RUSAGE_THREAD)` are a proxy for wakeups. Compare a readiness-driven transport on the same host.

**Completed 2026-12-07.** Selected a readiness-driven GIO StatusNotifierItem with a public Open/Quit menu. In the same five-second Release comparison, the native transport recorded 10 main-thread voluntary context switches before first open and 10 after hiding. The full background budget belongs to R-005. Cold tray startup did not load the Vulkan loader. [Tray transport decision](architecture/0002-plasma-tray.md)

**Verification** On Arch, Plasma/KWin 6.8.4 Wayland, a real panel registered the advancing in-memory pixmap. In an isolated Plasma session, panel captures at 1× and 1.5× contained the graph. Activation opened a decorated SDL window. Close hid it, the graph advanced while hidden, reopening preserved its recent columns, and Quit removed the item. Restarting the isolated watcher surfaced a fallback window and re-registered the running item. The post-implementation window-lifecycle comparison identified minimized restoration and display-scale events as distinct from hide/show and resize. Both now have explicit handling. The activation and menu checks are repeatable with `python3 tools/checkPlasmaTray.py build/linux-clang-release/procglass` on Plasma. Debug and Release each passed all four CTests. The same native smoke passed with the SDL X11 backend under Xwayland. A standalone X11 session was not exercised.

### R-001 · Initialize the project and its first headless build

**Completed 2026-12-07.** Added the C++23 CMake/Ninja skeleton, Debug and Release presets, portable bounded CPU history, Linux aggregate-counter reader, and the `procglass` executable with `--replay`, `--sample`, and `--version`. Added contributor guidance and the ownership decision.

**Acceptance** The first-party tests exercise interval coverage, unequal durations, clipping, gaps, eviction, CPU counter reset and Linux accounting. Replay runs through the executable without a display and returns 50.0% over 3000 of 4000 ms. Native window and tray validation belongs to R-002 and R-004.

**Verification** On Arch Linux x86-64, Clang 23.1.5 Debug and Release each passed `core.cpu-history`, `linux.cpu-counters`, and `app.replay`. GCC 16.2.1 passed both library tests with `PROCGLASS_BUILD_APP=OFF`. The live `--sample` command read host CPU counters. Roadmap ID/reference checks, Markdown links, formatting, and whitespace checks passed.

**Dependency migration, 2026-12-07.** Converted both project commits to Git SHA-1 and replaced the source-archive bootstrap with Git submodules under `external/`. The parent commit pins the same SDL3, Dear ImGui, and volk revisions used for the initial build. The Debug and Release presets each passed all three tests with these submodules. With the submodules absent, desktop configuration printed the Git initialization command and the headless build passed both library tests. [Dependency workflow and licenses](DEPENDENCIES.md)
