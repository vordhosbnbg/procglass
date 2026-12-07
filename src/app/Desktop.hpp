#pragma once

namespace procglass {
enum class DesktopSource { live, workloads, replay };
int runDesktop(DesktopSource source);
} // namespace procglass
