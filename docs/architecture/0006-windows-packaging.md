# 0006. Share one desktop payload between Windows distribution formats

Accepted 2026-12-12 for R-075 and R-076. [Roadmap](../ROADMAP.md) · [Build and verification](../PACKAGING.md#build-the-windows-x64-packages)

CMake owns the version and the desktop install rules. CPack stages both executables, readme and license notices once. When signing is configured the packaging script signs the staged executables, builds and signs the MSI, then lets CPack archive the same files. CI checks the installed files against the extracted ZIP and verifies both package digests before combining the release manifest. The installer toolchain is a build prerequisite. The application and its runtime dependencies are identical in both formats.

From 0.18.38, the MSI uses the 64-bit Program Files directory, a common Start menu shortcut and an optional machine-wide sign-in entry. The change of scope and key paths requires new component identities. Keep the upgrade code and feature names. [Windows Installer upgrades](https://learn.microsoft.com/en-us/windows/win32/msi/major-upgrades) require matching installation contexts. Detect the previous per-user marker and explain how to remove that copy first. ProcGlass keeps settings under each user’s Local AppData. Portable copies share those preferences and the per-session activation mechanism.

Use Windows Installer feature migration for the sign-in choice and a major upgrade inside the installation transaction. Windows Restart Manager can ask the tray window to quit even before a timeline exists. A canceled request keeps recording. A confirmed shutdown ends the in-memory recording. The installer does not terminate processes by executable name or install a background service.

Install the [NVIDIA sampler](0007-windows-nvidia-sessions.md#on-demand-scheduled-sampler) beside the desktop. Registration requires a separate user action. A deferred uninstall action runs before file removal under the installer’s system account. It removes only matching protected sampler tasks. Skip cleanup during major upgrades and allow uninstall to finish if Task Scheduler is unavailable.
