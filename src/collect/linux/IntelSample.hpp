#pragma once

#include <array>
#include <cstdint>

namespace procglass {
// Fixed, host-local snapshot for the single integrated i915 GT at 0000:00:02.0.
// The first four counters are engine busy ns, followed by GT requests and GPU energy.
struct IntelCount {
    std::uint64_t value{}, enabled{}, running{};
};

struct IntelSample {
    static constexpr unsigned engines = 0xf, traffic = 0x10, power = 0x20;
    std::uint64_t bootNs{}, awakeNs{};
    double bytesPerRequest{}, joulesPerTick{};
    std::uint64_t sleepMs{UINT64_MAX};
    std::uint32_t clockMHz{UINT32_MAX};
    std::uint16_t opened{}, measured{};
    std::array<IntelCount, 6> counters{};
};

static_assert(sizeof(IntelCount) == 24 && sizeof(IntelSample) == 192);
} // namespace procglass
