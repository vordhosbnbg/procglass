#pragma once
#include <compare>
#include <cstdint>
namespace procglass {
// Relative to one boot. An exec keeps this identity; a reused PID starts a new lifetime.
struct ProcessKey {
    std::uint32_t pid{};
    std::uint64_t started{};
    auto operator<=>(const ProcessKey&) const = default;
};
} // namespace procglass
