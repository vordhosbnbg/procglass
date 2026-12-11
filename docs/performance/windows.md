# Windows capture and desktop costs

Measured on Windows 11 x64 build 26200 with an Intel Core i7-5820K (12 logical processors), GeForce RTX 3080 Ti, NVIDIA 616.64, a 3840 × 2160 display at 120 Hz and 200% Windows scaling. LLVM-MinGW Clang 23.1.4 and Ninja built Release binaries. The collector at `149cec4` uses 100 ms hardware and 500 ms process intervals with five-minute retention. The default layout tracks CPU, RAM, GPU, VRAM, disk and network.

## Collection

The 0.13.28 sampler probe starts the production recorder with process capture enabled. Its main thread sleeps on standard input until after the build completes. It then requests one owned publication, destroys the recorder, and counts historical process names beginning with the given prefix. This measures a delayed reader without a running tray or renderer.

Use the native [Windows build prerequisites](../BUILDING.md#headless-builds-and-checks) and a separate build directory for the workload.

```powershell
cmake --preset windows-clang-headless-release
cmake --build --preset windows-clang-headless-release --target procglass_sampler_probe
cmake --preset windows-clang-headless-release -B build/windows-closed-build -DBUILD_TESTING=OFF
./build/windows-clang-headless-release/procglass_sampler_probe.exe clang
```

In another terminal, run the following build. Wait at least a second after it ends, then press Enter in the probe. For repetitions use `ninja -C build/windows-closed-build -t clean` on this dedicated workload directory before starting each run.

```powershell
cmake --build build/windows-closed-build --target procglass_windows procglass_presentation -j 8
```

Two paired runs reversed the order of the absent and sampler modes. After three seconds of sampler warm-up, each run measured eight idle seconds followed by the clean parallel build. The recorder had no reader for a further 1.2 seconds. CPU is the change in process processor time in milliseconds per wall second, including all threads. Working set includes shared mappings. Short CPU intervals are sensitive to Windows accounting granularity. Exact scheduler wakeups were unavailable. Frame tracing was off throughout.

| Mode | Idle CPU ms/s | Idle working set MiB | Build CPU ms/s | Build working set MiB | Build seconds |
| --- | ---: | ---: | ---: | ---: | ---: |
| Absent | — | — | — | — | 10.75, 10.84 |
| Recorder only | 7.80, 3.90 | 38.67, 38.58 | 9.77, 7.25 | 40.32, 40.18 | 11.20, 10.77 |

Both observations preserved full aggregate CPU coverage over the measured archive (23,406 and 22,907 ms). Of 47 and 46 process frames, 21 and 20 contained Clang processes with CPU readings. The maximum summed Clang CPU was 8.03 and 8.06 cores, respectively. Up to 16 matching processes appeared in a frame, including compiler drivers. These figures describe observable processes. Workers that finish between samples may be missed. The small build-time differences do not establish an overhead estimate.

## Desktop

Use the same parallel build as above. The Windows desktop probe links the production desktop objects with a separate entry point. Close any running live session first. Each mode opens the live timeline for 90 seconds. The scrub mode queues SDL mouse motion across the CPU plot at a nominal 30 Hz, with a four-second round trip. Events stay in the app. CPU measurements include the probe timer and exclude Explorer and the compositor.

```powershell
cmake --preset windows-clang-release
cmake --build --preset windows-clang-release --target procglass procglass_windows_scrub_probe
./build/windows-clang-release/procglass_windows_scrub_probe.exe visible
./build/windows-clang-release/procglass_windows_scrub_probe.exe scrub
```

For tray measurements launch the ordinary executable without arguments. Measure before the first open, launch it again to open the timeline, then close it with Escape and measure the hidden process. Set `PROCGLASS_TRACE_FRAMES=1` only for separate submission diagnostics. On Windows, direct stderr to a file handle when tracing. A slow pipe reader can substantially change frame pacing.

The two tray runs used `149cec4` with six default tray graphs. They shared a process across cold, open and hidden states. The two visible modes used `3a8cedc` with the corrected high-DPI startup size of 1,800 × 1,200 physical pixels and a 30-second history view. For each visible mode, one process warmed up for 32 seconds, then ran two eight-second idle observations, each immediately followed by the same eight-job build used for the recorder. The scrub run queued 2,687 motion events over 90 seconds. Frame tracing was off during timing.

| Mode | Idle CPU ms/s | Idle working set MiB | Build CPU ms/s | Build working set MiB | Build seconds |
| --- | ---: | ---: | ---: | ---: | ---: |
| Tray before opening | Below resolution twice | 48.00, 48.14 | 4.51, 13.93 | 48.08, 49.82 | 10.40, 11.22 |
| Tray after hiding | Below resolution twice | 97.93, 98.19 | 7.01, 3.07 | 98.12, 98.22 | 11.14, 10.19 |
| Visible idle | 93.70, 101.42 | 162.51, 165.84 | 179.27, 154.64 | 165.78, 165.89 | 10.63, 10.61 |
| Scrubbing | 138.43, 44.88 | 204.02, 204.17 | 151.01, 44.52 | 204.05, 203.31 | 10.76, 10.53 |

The short tray observations recorded no processor time increment, despite continuing sampler and shell work. Windows accounted for CPU in 15.625 ms steps in this run. The spread between scrubbing observations is large. These runs cannot establish a relative speed advantage or a tight CPU budget. The hidden process retained roughly 50 MiB more working set than the unopened tray, including loaded Vulkan and vendor modules. The original Plasma CPU-only memory budget does not describe this collector or desktop.

In separate diagnostics the cold tray and the hidden renderer submitted zero frames. From seconds 32 through 40 of the scrub trace, the app submitted 960 frames including 239 paint attempts with pointer input and recorded zero ImGui allocations. Live and replay from the MSVC 0.13.26 ZIP each submitted 960 frames from seconds 4 through 12 at the earlier 900 × 600 physical size. Submission counts do not measure compositor presentation. Six one-second WDDM samples during warm-up gave median busiest process engine usage of 2.38% visible and 6.72% scrubbing. The first visible reading included startup work.

### Longer tray observations

To resolve the short idle samples, a second live process at `c100bbf` stayed in the tray through a clean package build. During a 30-second segment of the eight-job build the app used 30.18 CPU ms/s. After the build it ran for 40 seconds without a window, opened and closed to the tray, then ran for another 40 seconds. These are single observations with tracing disabled. The [process cycle counter](https://learn.microsoft.com/en-us/windows/win32/api/realtimeapiset/nf-realtimeapiset-queryprocesscycletime) provides a second measure of work independent of the processor-time increments.

| State | Idle CPU ms/s | Million cycles/s | Working set MiB |
| --- | ---: | ---: | ---: |
| Before first open | 17.57 | 31.64 | 50.61 |
| After hiding | 15.22 | 27.60 | 97.44 |

Use the longer observations as a reference when testing future changes. Both states retained 14 WDDM engine counter instances. Across six additional one-second observations while hidden, the busiest instance reported 0.00% to two decimal places. Exact scheduler wakeups remain unmeasured.
