# 0006. Share one desktop payload between Windows distribution formats

Accepted 2026-12-12 for R-075 and R-076. [Roadmap](../ROADMAP.md) · [Build and verification](../PACKAGING.md#build-the-windows-x64-packages)

CMake owns the version and the desktop install rules. CPack stages the executable, readme and license notices once. When signing is configured the packaging script signs the staged executable, builds and signs the MSI, then lets CPack archive the same files. CI checks the installed files against the extracted ZIP and verifies both package digests before combining the release manifest. The installer toolchain is a build prerequisite. The application and its runtime dependencies are identical in both formats.

Keep the Windows Installer upgrade code, component identities and feature names stable across releases. The per-user MSI owns its application directory, Start menu shortcut, optional Startup shortcut and installer registry markers. The application owns the separate settings directory. The ZIP writes no installer registration. An installed copy and a portable copy use the same preferences and the same per-session activation mechanism.

Use Windows Installer feature migration for the sign-in choice and a major upgrade inside the installation transaction. Windows Restart Manager can ask the tray window to quit even before a timeline exists. A canceled request keeps recording. A confirmed shutdown ends the in-memory recording. The installer does not terminate processes by executable name or install a background service.
