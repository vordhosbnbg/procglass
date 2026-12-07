#pragma once

namespace procglass {
enum class DesktopSource { live, replay };
int runDesktop(DesktopSource source);
} // namespace procglass
