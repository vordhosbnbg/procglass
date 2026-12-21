#pragma once
#include "collect/windows/NvidiaDirectDriver.hpp"

#if defined(PROCGLASS_DIRECT_PROFILE) && defined(PROCGLASS_WINDOWS_GENERATED)
namespace procglass::nvidia::topology {
#include "WindowsCounterLayout.inc"
} // namespace procglass::nvidia::topology
#endif
