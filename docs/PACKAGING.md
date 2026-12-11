# Linux packages

## Stage a release build

Install the Linux desktop and [BPF collector](BPF-COLLECTOR.md) build dependencies plus LLD, and initialize the pinned submodules. Build with the dedicated packaging preset.

```sh
cmake --preset linux-clang-package
cmake --build --preset linux-clang-package
ctest --preset linux-clang-package
```

The build stages separate `Desktop` and `Collector` install components under `build/linux-clang-package/stage/desktop` and `build/linux-clang-package/stage/collector`. It rebuilds those roots from the install rules. Staging strips the ELF executables with CMake’s install-time strip tool. The version and replay checks can also run from the staged roots.

```sh
build/linux-clang-package/stage/desktop/usr/bin/procglass --version
build/linux-clang-package/stage/desktop/usr/bin/procglass --replay
build/linux-clang-package/stage/collector/usr/lib/procglass/procglass-collector --version
```

Use the ordinary Debug and Release presets for development and profiling.

## Install on Arch Linux x86-64

Download the `procglass` package from the release. Save `SHA256SUMS` with the files you download and verify them from that directory with `sha256sum --check --ignore-missing SHA256SUMS`. Substitute the release version for `VERSION` in the commands below. [ProcGlass releases](https://github.com/vordhosbnbg/procglass/releases)

```sh
sudo pacman -U ./procglass-VERSION-1-x86_64.pkg.tar.zst
```

For 100 ms workload capture, install the optional collector and enable its socket once. Sign out of the desktop and back in after joining the group. ProcGlass shows the effective backend in **Settings → Workload capture**. [BPF kernel requirements and service diagnostics](BPF-COLLECTOR.md#systemd-deployment)

```sh
sudo pacman -U ./procglass-collector-VERSION-1-x86_64.pkg.tar.zst
sudo usermod -aG procglass-monitor "$USER"
sudo systemctl enable --now procglass-collector.socket
```

The socket starts the helper when an authorized client connects. Stopping both the service and socket, or removing the collector package, lets the desktop return to four-second procfs captures. Pacman upgrades keep the socket setting and restart an active helper to load its new executable.

## Build the Arch packages locally

Start from the release commit with recursive submodules initialized. The version supplied to the staging tool must match the CMake project version. The tool archives the committed project and each pinned submodule and uses the resulting checksums in the `PKGBUILD`. Run `makepkg` as a regular user. It can install build dependencies with `--syncdeps` before building and checking the local archive.

```sh
python3 tools/prepareArchPackage.py --tag vVERSION --output "$PWD/build/arch-stage"
cd build/arch-stage
makepkg --syncdeps --check
```

## Publish a release

Every branch and tag push runs the ordinary Clang Release build and CTest. Push a `vMAJOR.MINOR.PATCH` tag for a commit with the corresponding CMake version to publish a release. CI builds the two Arch packages from the pinned source archive and checks the installed binaries. The release includes the packages, the complete source archive, and `SHA256SUMS`. The notes cover the commits since the preceding published version on that tag’s history, or the full history for the initial release.

Use `gh workflow run ci.yml --ref BRANCH -f version_tag=vVERSION` to rehearse the release checks against a branch. Use the CMake version at that revision. The run builds and stores the release assets as a workflow artifact. GitHub Release publication runs only on a pushed version tag.

## Rebuild the Arch CI image

The image workflow builds `ci/arch/Dockerfile` on Mondays and accepts manual runs with `gh workflow run arch-image.yml`. It updates the Arch packages, runs the Release and package checks with networking disabled, and reports the published image digest in the job summary. The registry tag identifies the workflow run and attempt so older digests remain available. [Image workflow](../.github/workflows/arch-image.yml)

For the first rollout, land and run the rebuild workflow before switching CI to the image. Once a candidate passes, use its full `ghcr.io/…@sha256:…` reference for the shared container in `ci.yml`. Commit the pin, check the Release job on push, then dispatch a package rehearsal for the CMake version at that revision. [CI workflow](../.github/workflows/ci.yml)

To roll back a later refresh, restore the previous digest in the same file and run the Release check and package rehearsal again. Keep the corresponding registry version available while a supported branch or release tag references it.
