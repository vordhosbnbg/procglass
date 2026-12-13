# Build dependencies

ProcGlass uses the Git SHA-1 object format. Each ProcGlass commit records the exact commits for its desktop dependencies as Git submodules under `external/`. Their public upstream URLs are in [.gitmodules](../.gitmodules). Run `git submodule status --cached` to see the recorded revisions.

| Source | Role in ProcGlass | Upstream license |
| --- | --- | --- |
| [SDL3](https://github.com/libsdl-org/SDL/tree/7071efb6a3a4b3a63d6a1a46516d846ae088ee2c) | Static desktop window, input, and platform integration. This development snapshot includes an in-memory StatusNotifierItem pixmap backend for the Plasma tray experiment. | zlib, `LICENSE.txt` |
| [Dear ImGui](https://github.com/ocornut/imgui/tree/b61e56346a92cfcaf1f43a545ca37b0b32239654) | Core widgets and SDL3/Vulkan backends, pinned to v1.92.8-docking. The timeline can draw its own geometry within the window. | MIT, `LICENSE.txt` |
| [volk](https://github.com/zeux/volk/tree/916c68bc71a4ea519ed0f20e8975c7a74fc77a2c) | Static Vulkan function loader used by the ImGui Vulkan backend. Vulkan headers, the runtime loader, and GPU drivers come from the host. | MIT, `LICENSE.md` |
| [Inter 4.1](https://github.com/rsms/inter/tree/e3a3d4c57d5ecc01453a575621882a384c1995a3) | Bundled interface face from `docs/font-files/InterVariable.ttf`. | SIL Open Font License 1.1, `LICENSE.txt`. |
| [Hack 3.003](https://github.com/source-foundry/Hack/tree/b47d21f808fbf4784565feccde2213ef2af924b3) | Bundled technical face from `build/ttf/Hack-Regular.ttf`. | MIT and Bitstream Vera notices, `LICENSE.md`. |
| [Zstandard 1.5.7](https://github.com/facebook/zstd/tree/f8745da6ff1ad1e7bab384bd1f9d742439278e99) | Windows static font decompressor and native build-time font compression tool. | BSD-3-Clause, `LICENSE`. |

| [libbpf 1.8.0](https://github.com/libbpf/libbpf/tree/85c0d575a447651bbeb8e2376eacd64c30dce9a6) | Optional Linux helper. Builds offline with the host libelf and zlib. | BSD-2-Clause or LGPL-2.1-only. |

The host `zstd` tool compresses the original font files for embedding. The desktop links against the system `libzstd` and decompresses the fonts when it initializes the atlas. Closing to the tray releases the atlas. Distribute the generated `licenses/inter.txt` and `licenses/hack.txt` alongside the executable.

The [Windows packaging step](PACKAGING.md#build-the-windows-x64-packages) uses the WiX CLI and matching UI extension as host tools. [Stage both](../tools/ci/stageWix.ps1) before building offline. When updating them, check the upstream tool licenses and support status, update both SHA-256 digests and tool paths together, then verify the wizard, upgrades and removal against an existing MSI. Keep the [Windows package identities](architecture/0006-windows-packaging.md) stable.

On Windows, the pinned Zstandard source builds the compressor and static decompressor offline. Linux retains its system compressor and library. Windows icon generation uses a first-party Direct2D/WIC build tool and the software WARP device to render the existing vector master at 128 and 256 pixels. These build-time graphics libraries are separate from the desktop's Vulkan device and are never initialized by tray-only monitoring. Linux retains `rsvg-convert` for the same asset pipeline.

The desktop build compiles the chart shaders with the host `glslc` executable and embeds their Vulkan 1.0 SPIR-V in ProcGlass. The core-only build skips shader compilation. The optional helper uses Clang’s BPF backend and [the Linux BPF collector build instructions](BPF-COLLECTOR.md).

The Linux desktop links against the host GLib/GIO session-bus API and Wayland/X11 client libraries for native input readiness. CMake discovers these through pkg-config. The optional native Plasma smoke check uses Python GObject bindings (Arch package `python-gobject`).

Use `git clone --recurse-submodules` for a new checkout or `git submodule update --init --recursive` from an existing one. Git fetches the pinned revisions. CMake builds from those local trees and can configure offline. A core-only build with `PROCGLASS_BUILD_APP=OFF` can skip submodule initialization.

The desktop build generates a local copy of SDL’s Wayland window backend. Vulkan windows using incremental present opt in to skipping SDL’s extra full-window damage request. EGL windows retain the viewport workaround. Recheck the callback and protocol trace when updating the SDL pin. [Build integration](../cmake/SdlWaylandDamage.cmake)

The [cursor integration](../cmake/SdlWaylandCursor.cmake) also adapts a build-tree copy of SDL’s Wayland mouse backend. SDL resolves compositor shapes and client cursor images before deciding whether it needs animation. Start the cursor reader at the first animated surface and move an existing static surface to its queue before creating the frame callback. The pinned startup routine falls through to cleanup on a second call. Reuse the worker until SDL shuts down. If startup fails, the surface stays on the default queue for the main event pump.

On an SDL update, recheck both source matches, callback queue inheritance, startup failure and shutdown. On Wayland, build the optional probe with `cmake --build --preset linux-clang-release --target procglass_wayland_cursor_probe` and run `python3 tools/checkWaylandCursor.py build/linux-clang-release/procglass_wayland_cursor_probe`. Keep the pointer over the window as it hides and reopens. The check needs a static arrow and resize theme, OpenGL and Wayland client tracing. Repeat with fractional scaling and without compositor cursor shapes.

To update a dependency, fetch the chosen upstream tag or commit inside its submodule, check it out, and stage the submodule path in ProcGlass. Update the corresponding link above, retain upstream notices, and run a clean configure/build/CTest cycle. Include the staged revision and documentation in the same commit. SDL changes also need a native Plasma check of tray activation, icon updates, idle wakeups, and window lifecycle. Distribution work must carry the applicable notices into the package.
