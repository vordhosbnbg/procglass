#pragma once
#include "collect/linux/WorkloadOptions.hpp"

namespace procglass {
enum class DesktopSource { live, workloads, replay };
int runDesktop(DesktopSource source, WorkloadOptions options = {}, bool showWindow = false);
} // namespace procglass
