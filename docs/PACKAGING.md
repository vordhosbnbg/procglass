# ProcGlass packages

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

The package installs both executables and enables the system socket. Launch ProcGlass from your active local login and systemd starts the helper on the first connection. ProcGlass uses four-second procfs captures if fast capture is unavailable and shows the effective backend in **Settings → Workload capture**. [BPF kernel requirements and service diagnostics](BPF-COLLECTOR.md#systemd-deployment)

When upgrading an earlier split release, accept removal of the old `procglass-collector` package if pacman prompts. The upgrade enables the socket. Subsequent upgrades preserve the socket's enablement setting and restart an active helper to load its new executable.

## Build the Arch package locally

Start from the release commit with recursive submodules initialized. The version supplied to the staging tool must match the CMake project version. The tool archives the committed project and each pinned submodule and uses the resulting checksums in the `PKGBUILD`. Run `makepkg` as a regular user. It can install build dependencies with `--syncdeps` before building and checking the local archive.

```sh
python3 tools/prepareArchPackage.py --tag vVERSION --output "$PWD/build/arch-stage"
cd build/arch-stage
makepkg --syncdeps --check
```

## Publish a release

Every branch and tag push tests Linux and Windows and builds the Windows ZIP. Push a `vMAJOR.MINOR.PATCH` tag for a commit with the corresponding CMake version to publish a release. CI builds one Arch package from the pinned source archive and checks both installed binaries. The release job verifies both platform manifests and uploads the Arch package, Windows x64 ZIP, complete source archive, and a combined `SHA256SUMS`. It checks all four uploaded digests before publishing. The notes cover the commits since the preceding published version on that tag’s history, or the full history for the initial release.

Use `gh workflow run ci.yml --ref BRANCH -f version_tag=vVERSION` to rehearse the release checks against a branch. Use the CMake version at that revision. The run stores `arch-release` and `windows-release` artifacts and checks their combined manifest. GitHub Release publication runs only on a pushed version tag.

## Build the Windows x64 ZIP

Initialize the pinned submodules and use an x64 Visual Studio Developer PowerShell with CMake, Ninja, and the Vulkan SDK's `glslc` available. CI stages the SDK with the official LunarG checksum before configuring. Build and verify the portable package offline after the prerequisites are present.

```powershell
cmake --preset windows-msvc-package
cmake --build --preset windows-msvc-package
ctest --preset windows-msvc-package
./tools/ci/buildWindowsPackage.ps1
```

The script extracts `build/windows-distribution/procglass-VERSION-windows-x64.zip` to a temporary directory, checks the executable version and notices, and exercises replay and live CPU sampling from the extracted copy. The package uses the Windows GUI subsystem and a static C++ runtime. A Vulkan-capable driver is required for the window. See [running ProcGlass on Windows](WINDOWS.md).

CI downloads the ZIP and its checksum onto a second Windows runner without staging the SDK or entering a compiler shell. It verifies the digest before extraction, limits PATH to the Windows system directories and repeats the display-free launch checks. To verify a downloaded `windows-release` artifact locally, unpack the artifact wrapper and run `./tools/ci/testWindowsPackage.ps1 -DistDir PATH -Version VERSION` on the directory containing the ZIP and `SHA256SUMS.windows`. Use the numeric version without a leading `v`.

For local LLVM-MinGW builds, use `windows-clang-package` and pass `-BuildDir build/windows-clang-package` to the verification script.

## Build the Windows installer

Use 64-bit PowerShell 7 and an x64 .NET runtime (tested with .NET 10). Before working offline, run `./tools/ci/stageWix.ps1` once. It checks the SHA-256 digests of the [WiX CLI](https://www.nuget.org/packages/wix/5.0.2) and [WiX UI](https://www.nuget.org/packages/WixToolset.UI.wixext/5.0.2) and extracts both into the build tree. Neither tool is required on the user's machine.

After building the ZIP, extract it to a new directory. Pass the directory containing `procglass.exe` as `$payload`.

```powershell
./tools/ci/buildWindowsMsi.ps1 -Payload $payload -BuildDir build/windows-msvc-package -DistDir build/windows-distribution
```

In a disposable Windows profile, run `./tools/ci/testWindowsInstall.ps1 -Msi $msi -Payload $payload` with the path to the MSI. This installs and uninstalls the product twice. The fixture refuses to replace an existing installation or shortcuts. Add `-PreviousMsi $older` to test upgrades and downgrade rejection with a temporary preferences file. This requires an unused preferences directory. On an interactive desktop with Explorer, also pass `-RunTray` to exercise Restart Manager with the older application running.

For unattended installation, use `msiexec /i "PATH.msi" /qn /norestart` as the intended user. Append `ADDLOCAL=Monitor,Startup` for a new installation with automatic startup. Use the same install command without feature overrides to upgrade, or `msiexec /x "PATH.msi" /qn /norestart` to remove it.

## Rebuild the Arch CI image

The image workflow builds `ci/arch/Dockerfile` on Mondays and accepts manual runs with `gh workflow run arch-image.yml`. It updates the Arch packages, runs the Release and package checks with networking disabled, and reports the published image digest in the job summary. The registry tag identifies the workflow run and attempt so older digests remain available. [Image workflow](../.github/workflows/arch-image.yml)

To adopt a candidate, copy its full `ghcr.io/…@sha256:…` reference into `jobs.release-build.container.image` in `ci.yml`. The Arch package job uses the same container definition. Commit the pin, check the Release job on push, then dispatch a package rehearsal for the CMake version at that revision. [CI workflow](../.github/workflows/ci.yml)

To roll back a later refresh, restore the previous digest in the same file and run the Release check and package rehearsal again. Keep the corresponding registry version available while a supported branch or release tag references it.
