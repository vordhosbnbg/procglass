#pragma once
#include "collect/windows/NvidiaDirectLayout.hpp"
#include <filesystem>

namespace procglass::windows::detail::direct {
enum class ProfileSource { rejected, generated, cached };

// Stable cache identity. Never persist a Windows adapter LUID across boots.
struct Target {
    std::uint64_t driver{};
    Word device{}, subsystem{}, revision{}, bus{}, slot{}, function{};
    std::array<char, 96> uuid{}, bios{};
    Word architecture{}, implementation{}, cores{}, smMHz{}, memoryMHz{}, busWidth{};
    topology::Layout layout{};
    double executionRate() const {
        return cores * 1e6 * smMHz;
    }
    double bandwidthRate() const {
        return busWidth / 8.0 * 2e6 * memoryMHz;
    }
};
[[nodiscard]] bool identify(Device& device, std::uint64_t luid, std::string_view adapterId, Target& target);
[[nodiscard]] bool compatible(const Target& target);

// No cache access for probes without a path. Acquisition never writes a file.
[[nodiscard]] ProfileSource resolveProfile(const Target& target, const std::filesystem::path& path, Profile& result);
// Only after the decoder has published a complete interval.
[[nodiscard]] bool saveProfile(const Target& target, const std::filesystem::path& path, const Profile& profile);
} // namespace procglass::windows::detail::direct
