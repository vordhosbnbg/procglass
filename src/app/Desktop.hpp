#pragma once
#include "collect/linux/WorkloadOptions.hpp"

#if defined(_WIN32)
#include "app/WindowsTray.hpp"
#endif

namespace procglass {
enum class DesktopSource { live, workloads, replay };
int runDesktop(DesktopSource source, WorkloadOptions options = {}, bool showWindow = false);
#if defined(_WIN32)
// Private session with default settings and a caller-supplied shell for desktop measurements.
int runWindowsDesktopProbe(WindowsTray::NotifyIcon notify, bool expectReopen);
#endif
} // namespace procglass
