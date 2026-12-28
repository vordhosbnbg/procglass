#include "app/MetricFormat.hpp"
#include <cmath>
#include <cstdio>
namespace procglass {
Label formatValue(double value, Unit unit) {
    Label label{};
    if (!std::isfinite(value))
        std::snprintf(label.data(), label.size(), "n/a");
    else if (unit == Unit::cycles) {
        constexpr std::array prefixes{"", "k", "M", "G", "T", "P", "E"};
        std::size_t i{};
        while (value >= 1000 && i + 1 < prefixes.size()) {
            value /= 1000;
            ++i;
        }
        if (i)
            std::snprintf(label.data(), label.size(), "%.1f%s cycles", value, prefixes[i]);
        else
            std::snprintf(label.data(), label.size(), "%.0f cycles", value);
    } else if (unit == Unit::count)
        std::snprintf(label.data(), label.size(), "%.0f", value);
    else if (unit == Unit::yesNo)
        std::snprintf(label.data(), label.size(), "%s", value == 0 ? "No" : "Yes");
    else if (unit == Unit::percent)
        std::snprintf(label.data(), label.size(), "%.1f%%", value * 100);
    else if (unit == Unit::megahertz)
        std::snprintf(label.data(), label.size(), "%.0f MHz", value);
    else if (unit == Unit::watts)
        std::snprintf(label.data(), label.size(), "%.2f W", value);
    else if (unit == Unit::celsius)
        std::snprintf(label.data(), label.size(), "%.1f °C", value);
    else if (unit == Unit::cores)
        std::snprintf(label.data(), label.size(), "%.3f cores", value);
    else if (unit == Unit::seconds || unit == Unit::coreSeconds)
        std::snprintf(label.data(), label.size(), "%.3f %s", value, unit == Unit::seconds ? "s" : "core-s");
    else {
        constexpr std::array units{"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB", "ZiB"};
        std::size_t i = 0;
        while (std::abs(value) >= 1024 && i + 1 < units.size()) {
            value /= 1024;
            ++i;
        }
        std::snprintf(label.data(), label.size(), "%.1f %s%s", value, units[i],
                      unit == Unit::bytesPerSecond ? "/s" : "");
    }
    return label;
}
} // namespace procglass
