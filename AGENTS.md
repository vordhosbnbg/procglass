# ProcGlass

## Project boundaries and C++ conventions

- Read the [README](README.md) for build commands and the [roadmap](docs/ROADMAP.md) for accepted work and completion criteria.
- Use C++23, camelCase for functions, PascalCase for types, and the checked-in clang-format style. Prefer RAII, explicit ownership, and `std::expected` for recoverable failures.
- Keep history portable and headless. Linux collectors own OS reads. The desktop app owns SDL, ImGui, and Vulkan. Preserve capture timestamps, gaps, and observed coverage from collection through display. Follow the [history ownership decision](docs/architecture/0001-history-and-presentation.md).
- A queued or published view must own its data or retain an immutable owner until its last reader finishes. A slow reader must see consistent data even as the producer wraps its history ring. Borrow scratch storage only for the duration of a synchronous call.
- Pin external dependencies as Git submodules under `external/`. Keep configure and build offline and apply project warnings to first-party targets. Follow the [dependency update instructions](docs/DEPENDENCIES.md).

## Allocation and data layout

- An idle wake must allocate zero first-party work buffers. Check for work before preparing scratch space. After warm-up, design recurring sample, tray-update, and redraw paths for zero first-party heap allocations at a stable workload size. Allocate at startup, on discovery of new workloads, or when capture capacity changes.
- Bound histories, queues, scratch buffers, and derived caches. Set a capacity and define what happens when it fills. For variable-sized records, bound retained bytes as well as record count, including storage kept after a burst. Reuse buffers within those limits.
- Lay out data for its most frequent traversal. Keep sampled counters contiguous and store names, command lines, and service descriptions separately from numeric scans. Use a structure of arrays when a pass reads a few fields across many records. Keep fields together when callers consume them together.

## History queries, rendering, and SIMD

- Reuse preparation across views and frames. For example, keep extrema and covered duration for completed time buckets so a zoomed-out track can show a brief peak or flag partial coverage. Use the original intervals when zooming in to locate a gap. Moving the cursor should query the affected time range without rebuilding the graph. Give each derived index a byte budget and rules for append, eviction, and invalidation.
- Write bulk scans and reductions as contiguous scalar loops the compiler can vectorize. Add explicit SIMD when a representative Release benchmark shows an end-to-end gain worth its maintenance cost. Keep a portable scalar path, dispatch at runtime for instructions beyond the supported baseline, and test both paths on empty input, partial vectors, and gaps.
- Measure each mode that pays for an optimization. If a view gets faster by maintaining an index during collection, include the tray-only CPU time, memory, and wakeups in the comparison. Use the workloads in roadmap item R-005.

## Verification and commit cadence

- Report local installs, upgrades, configuration changes, and machine-specific troubleshooting in chat only. Do not update the roadmap, edit other tracked files, or create commits for these operations unless the user explicitly requests a repository change. This applies even when a local install follows development work.
- Commit each independently verifiable project change as soon as its focused checks pass. Split longer items at buildable boundaries. For example, history storage with wraparound tests, resident sampling, and publication with a delayed-reader test can each stand on their own. Include the relevant tests and documentation in the commit that changes behavior.
- Build and run the relevant CTest preset for code changes. For documentation-only changes, check links, roadmap references, and the diff. Limit roadmap verification notes to evidence relevant to the item's acceptance criteria. Include the preset or relevant environment, observed results, and any untested native behavior. Mark the item done when its acceptance checks pass. Record settled cross-module decisions in a short ADR.
- Use `linux-clang-debug` and `linux-clang-release` for routine development and verification. Reserve the `linux-clang-package` preset for package validation and release builds.
- For performance changes, record the workload, preset, before/after measurements, and trade-off. Use deterministic allocation counts for focused regression tests where practical. Keep machine-specific timing thresholds in benchmarks.

## Project versioning

The top-level [CMake project version](CMakeLists.txt) is authoritative. Derive executable and package versions from it. Apply these rules prospectively and include the highest applicable increment in the commit that triggers it.

| Change | Version action |
| --- | --- |
| First-party source, headers, tests, build, packaging or install logic, or a shipped dependency pin | Increment PATCH once per commit. |
| Completion of an identified group of related roadmap items | Increment MINOR once in the completing commit, reset PATCH to zero, and record the completed group in the roadmap. |
| Explicit owner direction to increment MAJOR | Increment MAJOR and reset MINOR and PATCH to zero. |
| Documentation, agent instructions, roadmap, ADRs, or benchmark results alone | Keep the current version. |
