#pragma once

#include <string_view>

namespace procglass {
struct WorkloadOptions {
    bool fast{};
    std::string_view collectorSocket;
    bool fallback{true};
    bool cpuOnly{};
    bool kernelMembership{};
    bool kernelResident{};
    bool kernelDeviceIo{};
    bool kernelGpu{};
    bool schedulerEvents{};
    std::string_view alternateCollectorSocket{};
};
} // namespace procglass
