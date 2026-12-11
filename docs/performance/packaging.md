# Release package size and desktop qualification

Measured on Arch Linux x86-64 on 2026-12-11 with Clang 23.1.5, CMake 4.5.1 and the same dependency pins. The ordinary Release reference enabled the optional helper. The table separates install stripping from changes to the runtime code and data.

| Build | Desktop ELF bytes | Collector ELF bytes |
| --- | ---: | ---: |
| Ordinary Release before stripping | 5,628,992 | 1,473,872 |
| Ordinary Release after stripping | 4,930,152 | 470,472 |
| Section collection and Zstandard fonts | 4,212,400 | 463,984 |
| With ThinLTO in the whole build, including the collector’s libbpf | 4,452,376 | 397,112 |
| Package settings with ThinLTO on the collector | 4,212,400 | 396,840 |

The desktop’s largest sections were `.text` (3,087,379 bytes), `.rodata` (1,119,682) and `.eh_frame` (375,456) in the stripped reference. Section collection and Zstandard brought them to 2,747,235, 838,712 and 312,132 bytes. The two compressed font payloads together saved about 248 KB and decompress to the original font files byte for byte. The desktop still draws with the same Inter and Hack files. Runtime font decompression uses the system `libzstd` when creating the atlas.

The package preset keeps section collection for both executables and applies ThinLTO to the collector and its pinned libbpf. Whole-desktop ThinLTO grew `.text` enough to outweigh reductions elsewhere. SDL already builds with its unused audio, camera, GPU, joystick, render and sensor facilities disabled. The package keeps the same Wayland, X11, Vulkan and tray paths.

| Physical test | Ordinary Release | Smaller desktop |
| --- | ---: | ---: |
| Tray CPU, median percentage of one core | 3.37% | 3.32% |
| Tray RSS, median | 54.25 MiB | 54.42 MiB |
| Untraced live CPU, range across two runs | 10.24–11.04% | 7.90–11.32% |

Each CPU sample used a 12-second window after warm-up with the same manually started helper and the app’s default 100 ms hardware and workload capture. Tray tests alternated the package and reference builds. The live overview followed newest history in a 900 × 600 logical-pixel window on physical KWin 6.8.4 Wayland at 119.88 Hz and scale 2. Live CPU varied between runs. The collector’s sampling cadence and the app’s physical presentation timing were checked separately with tracing.

In the matched 12-second Wayland traces, the smaller desktop presented 1,439 frames with a median spacing of 8.341 ms and a maximum of 8.470 ms. The reference presented 1,440 frames with a median of 8.342 ms and a maximum of 8.732 ms. Neither trace had a gap over 12 ms. Both recorded 170 BPF samples across the full 17-second launch and capture window. The smaller build also started with the SDL X11 backend under Xwayland and submitted 360 frames in three seconds. A separate Xvfb smoke test presented frames with Mesa Lavapipe.

## Arch release rehearsal

An offline Arch x86-64 guest built the `v0.13.0` rehearsal with the distribution’s `makepkg` flags and packaging compression. The desktop package was 2,213,595 bytes and the collector package was 196,098 bytes. The complete pinned source archive was 33,838,499 bytes. These archive sizes include the installed files and package metadata.
