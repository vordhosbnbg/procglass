#pragma once
#include "app/MetricFormat.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
struct GpuField {
    const char* name;
    Metric metric;
    Unit unit;
};
inline constexpr GpuField gpuFields[]{
    {"Render / compute", Metric::gpuRender, Unit::percent},
    {"Copy", Metric::gpuCopy, Unit::percent},
    {"Video", Metric::gpuVideo, Unit::percent},
    {"Video enhancement", Metric::gpuEnhance, Unit::percent},
    {"Clock", Metric::gpuClock, Unit::megahertz},
    {"RC6 sleep", Metric::gpuSleep, Unit::percent},
    {"Graphics traffic", Metric::gpuTraffic, Unit::bytesPerSecond},
    {"GPU power", Metric::gpuPower, Unit::watts},
};

template <class Write> bool visitGpuFields(const GpuActivityInterval* entry, bool endpoint, Write write) {
    bool any = false;
    if (entry)
        for (const auto& field : gpuFields) {
            const auto value = endpoint ? entry->endValue(field.metric, 0) : entry->activity.value(field.metric);
            if (std::isfinite(value)) {
                write(field.name, formatValue(value, field.unit));
                any = true;
            }
        }
    return any;
}
} // namespace procglass
