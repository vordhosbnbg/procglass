# Build dependencies

[SourcePins.cmake](../cmake/SourcePins.cmake) is the authoritative list of upstream revisions and archive SHA-256 digests. This repository uses the Git SHA-256 object format. An explicit source-archive bootstrap lets it consume upstream SHA-1 revisions and keeps the normal CMake build offline.

| Source | Role in ProcGlass | Upstream license |
| --- | --- | --- |
| [SDL3](https://github.com/libsdl-org/SDL/tree/7071efb6a3a4b3a63d6a1a46516d846ae088ee2c) | Static desktop window, input, and platform integration. This development snapshot includes an in-memory StatusNotifierItem pixmap backend for the Plasma tray experiment. | zlib, `LICENSE.txt` |
| [Dear ImGui](https://github.com/ocornut/imgui/tree/b61e56346a92cfcaf1f43a545ca37b0b32239654) | Core widgets and SDL3/Vulkan backends, pinned to v1.92.8-docking. The timeline can draw its own geometry within the window. | MIT, `LICENSE.txt` |
| [volk](https://github.com/zeux/volk/tree/916c68bc71a4ea519ed0f20e8975c7a74fc77a2c) | Static Vulkan function loader used by the ImGui Vulkan backend. Vulkan headers, the runtime loader, and GPU drivers come from the host. | MIT, `LICENSE.md` |

`cmake -P cmake/Bootstrap.cmake` prepares sources under the ignored `.deps/` directory. Verified archives are cached in `.deps/downloads/` and can be copied to an offline workstation. Bootstrap serializes writers, extracts into staging, and publishes each completed tree with a digest stamp. Treat the extracted trees as build inputs. If one is edited locally, move it aside and rerun bootstrap to restore the pinned source.

When changing a pin, update both its upstream revision and archive digest, retain upstream notices, and run a clean configure/build/CTest cycle. SDL changes also need a native Plasma check of tray activation, icon updates, idle wakeups, and window lifecycle. Distribution work must carry the applicable notices into the package.
