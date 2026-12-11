#pragma once
#include <cstdint>

namespace procglass::nvml {
// C ABI for the driver exports used in both collectors.
struct DeviceHandle;
struct Utilization {
    unsigned gpu, memory;
};
struct Memory {
    unsigned version{static_cast<unsigned>(sizeof(Memory)) | (2u << 24)};
    std::uint64_t total{}, reserved{}, free{}, used{};
};
static_assert(sizeof(Utilization) == 8);
static_assert(sizeof(void*) != 8 || sizeof(Memory) == 40);
} // namespace procglass::nvml
