#pragma once
#include "collect/nvidia/Target.hpp"
#include "collect/windows/NvidiaDirectLayout.hpp"
#include <filesystem>

namespace procglass::windows::detail::direct {
enum class ProfileSource { rejected, generated, cached };

using nvidia::Target;
[[nodiscard]] bool identify(Device& device, std::uint64_t luid, std::string_view adapterId, Target& target);
[[nodiscard]] bool compatible(const Target& target);

// No cache access for probes without a path. Acquisition never writes a file.
[[nodiscard]] ProfileSource resolveProfile(const Target& target, const std::filesystem::path& path, Profile& result);
// Only after the decoder has published a complete interval.
[[nodiscard]] bool saveProfile(const Target& target, const std::filesystem::path& path, const Profile& profile);
} // namespace procglass::windows::detail::direct
