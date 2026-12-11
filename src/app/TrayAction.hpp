#pragma once

namespace procglass {
enum class TrayAction { open, toggleWindow, quit, hostLost };
enum class DesktopInstance { primary, activated, unavailable };
using TrayHandler = void (*)(void*, TrayAction);
} // namespace procglass
