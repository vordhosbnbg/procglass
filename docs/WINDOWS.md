# ProcGlass on Windows

On Windows 11 x64, run the MSI to install ProcGlass for your account. Open ProcGlass from the Start menu. Setup places the files under `%LOCALAPPDATA%\Programs\ProcGlass`. The optional **Launch at sign-in** feature is off by default. To remove the installation, use Windows Settings → Apps → Installed apps.

For portable use, extract the ZIP and open `procglass.exe`. Both versions use a Vulkan-capable graphics driver for the timeline. ProcGlass runs as your user and starts recording as soon as it launches.

Run a newer MSI to upgrade. Setup can close a running installed copy, ending its in-memory recording. The upgrade keeps your preferences and launch-at-sign-in choice. Open ProcGlass again after setup. Uninstalling removes the shortcuts and installed files while keeping your settings.

Click a ProcGlass graph in the Windows notification area to open or hide the timeline. If Windows places the icons in its notification overflow, open the overflow from the taskbar. Use the tray context menu or Ctrl+Q from the timeline to quit. Closing the timeline normally sends the app back to the tray, where it continues recording.

You can also open `procglass.exe` again to bring back the running timeline with its recorded history. Live monitoring and `--tray-replay` each have their own instance per Windows login session.

Use the pencil in the title bar to choose graphs and the pushpin beside each chart to toggle its notification icon. The gear opens Settings for close and startup behavior. Preferences are stored in `%LOCALAPPDATA%\ProcGlass\settings.ini`.

The Windows port records machine CPU, physical RAM, physical disk transfers and network interface traffic. It records process CPU and working sets for processes it can read and reports missed rows. Hardware sampling starts at 100 ms. Process sampling runs every 500 ms. Short-lived processes can finish between samples. Device discovery runs at startup. Restart ProcGlass to discover newly attached devices. Command lines, process ancestry, and process disk attribution are outside the scope of the Windows process source.

GPU busy and dedicated VRAM are available on supported NVIDIA drivers with NVML. Windows GPU process attribution, shared GPU memory, other GPU vendors and temperatures are unavailable in this version. [Driver metrics](https://docs.nvidia.com/deploy/nvml-api/latest/api/group__nvmlDeviceQueries.html)

Use `--no-workloads` to capture hardware alone. Quit the current live session before changing capture mode. Launch with `--show-window` to open the timeline immediately. Use `--tray-replay` for deterministic hardware and process activity.

License notices are in the `licenses` directory.
