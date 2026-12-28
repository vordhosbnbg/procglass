#pragma once
#include <array>
namespace procglass {
enum class Unit {
    percent,
    bytes,
    bytesPerSecond,
    seconds,
    cores,
    coreSeconds,
    cycles,
    celsius,
    count,
    yesNo,
    megahertz,
    watts
};
using Label = std::array<char, 48>;
[[nodiscard]] Label formatValue(double value, Unit unit);
} // namespace procglass
