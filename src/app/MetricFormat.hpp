#pragma once
#include <array>
namespace procglass {
enum class Unit { percent, bytes, bytesPerSecond, seconds, cores, coreSeconds, celsius, count, yesNo };
using Label = std::array<char, 48>;
[[nodiscard]] Label formatValue(double value, Unit unit);
} // namespace procglass
