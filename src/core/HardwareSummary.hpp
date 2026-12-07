#pragma once
#include "core/HardwareHistory.hpp"

namespace procglass {
struct MetricSummary {
    Milliseconds covered{};
    double integral{}; // Rate × observed seconds. For a stall fraction this is seconds stalled.
    double mean{noReading}, peak{noReading}, start{noReading}, end{noReading};
};
[[nodiscard]] MetricSummary summarizeHardware(const HardwareHistory& history, Metric metric, Milliseconds begin,
                                              Milliseconds end, std::size_t gpuSlot = 0,
                                              std::size_t ioSlot = primaryIoDevice);
} // namespace procglass
