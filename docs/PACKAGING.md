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

Every branch and tag push tests Linux and Windows and builds the Windows MSI and portable ZIP. Push a `vMAJOR.MINOR.PATCH` tag for a commit with the corresponding CMake version to publish a release. CI builds one Arch package from the pinned source archive and checks both installed binaries. The release job verifies both platform manifests and uploads the Arch package, Windows x64 MSI and ZIP, complete source archive, and a combined `SHA256SUMS`. It checks all five uploaded digests before publishing. The notes cover the commits since the preceding published version on that tag’s history, or the full history for the initial release.

Use `gh workflow run ci.yml --ref BRANCH -f version_tag=vVERSION` to rehearse the release checks against a branch. Use the CMake version at that revision. The run stores `arch-release` and `windows-release` artifacts and checks their combined manifest. GitHub Release publication runs only on a pushed version tag.

## Build the Windows x64 packages

Initialize the pinned submodules. Use 64-bit PowerShell 7 in a Visual Studio x64 developer environment with CMake, Ninja, an x64 .NET runtime (tested with .NET 10) and the Vulkan SDK's `glslc` on PATH. CI stages the SDK with the official LunarG checksum.

Run `./tools/ci/stageWix.ps1` once before working offline. It checks the SHA-256 digests of the [WiX CLI](https://www.nuget.org/packages/wix/5.0.2) and [WiX UI](https://www.nuget.org/packages/WixToolset.UI.wixext/5.0.2) and extracts both into the build tree. Neither WiX nor .NET is required on the user's machine.

The reproducible CI baseline uses WiX 5.0.2, which is past its [community support window](https://docs.firegiant.com/wix/). To supply a separately maintained toolchain, skip staging and set `PROCGLASS_WIX_EXECUTABLE` and `PROCGLASS_WIX_UI_EXTENSION` to the absolute paths of `wix.exe` and its matching `WixToolset.UI.wixext.dll`. The same pair builds the real package and the upgrade fixture. Review the [upstream terms](https://docs.firegiant.com/wix/osmf/) when provisioning newer versions. The scripts do not accept licenses. Qualify changes with the installation checks below.

```powershell
cmake --preset windows-msvc-package
cmake --build --preset windows-msvc-package
ctest --preset windows-msvc-package
./tools/ci/buildWindowsPackage.ps1
```

CPack stages the desktop once. Its pre-build script passes those exact files to WiX and CPack then creates the ZIP. Both packages contain `procglass.exe` and `procglass-nvidia-sampler.exe` with static C++ runtimes. A Vulkan-capable driver is required for the window. Only the protected Program Files installation supports the on-demand task. See [running ProcGlass on Windows](WINDOWS.md).

Both presets include the [optional Ampere counters](WINDOWS.md) from repository sources. The [native generator](performance/nvidia-profile-portability.md#native-reference-generation) builds the verified reference offline. Packaging requires no Python installation. Packaging rejects private profiles, external templates, CUPTI and simulated replay. The archived executable checks layouts with `--check-nvidia` without reserving the GPU counters. Zero matches is valid. The build script verifies the two checksums in `build/windows-distribution/SHA256SUMS.windows`, MSI architecture, version and executable destinations, both archived executables, notices, replay and live CPU sampling. For LLVM-MinGW use `windows-clang-package` and pass `-BuildDir build/windows-clang-package` to the script. To create only a local ZIP without WiX, use `cpack --config build/windows-msvc-package/CPackConfig.cmake -C Release -D CPACK_PROCGLASS_ZIP_ONLY=ON`.

## Sign the Windows packages

Signing is optional. For a signed build, put the Windows SDK's [SignTool](https://learn.microsoft.com/en-us/windows/win32/seccrypto/signtool) on PATH. Set `PROCGLASS_SIGNING_THUMBPRINT` to the 40 hexadecimal digits identifying a trusted code-signing certificate in the current user's store, and `PROCGLASS_TIMESTAMP_URL` to the provider's RFC 3161 server. The private key must be available to the signing account. Timestamping requires network access.

The package script signs both staged executables before either package is created, then signs the finished MSI. It uses SHA-256 for file and timestamp digests. All three signatures must be trusted, timestamped and match the configured signer. An incomplete signing configuration or failed signature stops packaging. The ZIP is covered by its checksum and contains both signed executables.

For version tag pushes, set the two values above as repository variables and set `PROCGLASS_SIGNING_RUNNER` to the label of a trusted disposable Windows runner with that certificate, Explorer-independent installer support and the build prerequisites. Restrict signing runner access to trusted release workflows and protect version tags. Keep private keys out of the repo and workflow inputs. The fresh runner checks all three signatures again. With all three variables unset the build is unsigned. Branch builds and manual rehearsals use ordinary hosted runners without signing.

## Verify the Windows installer

CI passes `-TestUpgrade` to `buildWindowsPackage.ps1` on a disposable Windows runner. The test builds a temporary MSI with product version 0.0.0 from the same payload, upgrades to the real MSI, tests downgrade rejection and removes the installation. The fixture stays outside the distribution directory.

CI downloads both files and their manifest onto a fresh runner without compiler or SDK setup. It limits PATH to Windows system directories, verifies the packages and tests installation with and without launch at sign-in. To check a downloaded `windows-release` artifact locally without installing, run `./tools/ci/testWindowsPackage.ps1 -DistDir PATH -Version VERSION` on the directory containing both packages and the manifest. Use the numeric version without a leading `v`.

In an elevated shell on a disposable Windows machine, add `-TestInstall` to test installation and removal. For upgrades extract the ZIP, then run `./tools/ci/testWindowsInstall.ps1 -Msi $msi -Payload $payload -PreviousMsi $older` with the paths to both installers and the directory containing the extracted `procglass.exe`. The test requires unused installation, shortcut and preferences paths. On an interactive desktop with Explorer, also pass `-RunTray` to exercise Restart Manager with the older application running.

For unattended installation, use `msiexec /i "PATH.msi" /qn /norestart` from an elevated shell. All executable files install to `%ProgramFiles%\ProcGlass`. Append `ADDLOCAL=Monitor,Startup` for a new installation with automatic startup for all users. Use the same install command without feature overrides to upgrade, or `msiexec /x "PATH.msi" /qn /norestart` to remove it.

## Rebuild the Arch CI image

The image workflow builds `ci/arch/Dockerfile` on Mondays and accepts manual runs with `gh workflow run arch-image.yml`. It updates the Arch packages, runs the Release and package checks with networking disabled, and reports the published image digest in the job summary. The registry tag identifies the workflow run and attempt so older digests remain available. [Image workflow](../.github/workflows/arch-image.yml)

To adopt a candidate, copy its full `ghcr.io/…@sha256:…` reference into `jobs.release-build.container.image` in `ci.yml`. The Arch package job uses the same container definition. Commit the pin, check the Release job on push, then dispatch a package rehearsal for the CMake version at that revision. [CI workflow](../.github/workflows/ci.yml)

To roll back a later refresh, restore the previous digest in the same file and run the Release check and package rehearsal again. Keep the corresponding registry version available while a supported branch or release tag references it.
