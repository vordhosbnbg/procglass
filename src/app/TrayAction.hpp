#pragma once

namespace procglass {
enum class TrayAction { open, toggleWindow, quit, hostLost };
using TrayHandler = void (*)(void*, TrayAction);
} // namespace procglass
