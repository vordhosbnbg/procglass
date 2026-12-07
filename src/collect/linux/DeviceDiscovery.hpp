#pragma once
#include "core/HardwareHistory.hpp"
#include <filesystem>

namespace procglass {
void discoverIoDevices(DeviceNames& devices, const std::filesystem::path& sysClass = "/sys/class");
} // namespace procglass
