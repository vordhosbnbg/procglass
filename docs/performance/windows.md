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
