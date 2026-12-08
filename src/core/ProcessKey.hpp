#pragma once
#include <compare>
#include <cstdint>
#include <functional>
namespace procglass {
// Relative to one boot. An exec keeps this identity; a reused PID starts a new lifetime.
struct ProcessKey {
    std::uint32_t pid{};
    std::uint64_t started{};
    auto operator<=>(const ProcessKey&) const = default;
};
struct ProcessKeyHash {
    std::size_t operator()(ProcessKey key) const {
        return std::hash<std::uint64_t>{}(key.started ^ (std::uint64_t{key.pid} << 32));
    }
};
} // namespace procglass
