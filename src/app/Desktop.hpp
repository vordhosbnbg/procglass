#pragma once
#include "collect/linux/WorkloadOptions.hpp"

#if defined(_WIN32)
#include "app/WindowsTray.hpp"
#include <cstdint>
#endif

namespace procglass {
enum class DesktopSource { live, workloads, replay };
int runDesktop(DesktopSource source, WorkloadOptions options = {}, bool showWindow = false);
#if defined(_WIN32)
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
int runAdaReplay(WindowsTray::NotifyIcon notify = nullptr);
#endif
// Private session with default settings and a caller-supplied shell for desktop measurements.
namespace windows {
class Recorder;
}
struct CpuSnapshot;
class TimelineView;
struct WindowsDesktopProbe {
    bool fast{}, cold{};
    // Only the isolated probe supplies a callback. Return false to finish the run.
    bool (*sample)(windows::Recorder&, std::uint64_t submitted, bool visible, bool renderer){};
    void (*inspect)(const CpuSnapshot&, const WorkloadHistory&, const TimelineView&, bool visible){};
    bool nvidiaCounters{};
};
int runWindowsDesktopProbe(WindowsTray::NotifyIcon notify, bool expectReopen, WindowsDesktopProbe probe = {});
#endif
} // namespace procglass
