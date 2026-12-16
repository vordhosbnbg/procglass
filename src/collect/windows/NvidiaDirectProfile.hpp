#pragma once
#include "collect/windows/NvidiaDirectLayout.hpp"
#include <filesystem>

namespace procglass::windows::detail::direct {
enum class ProfileSource { rejected, generated, cached };

// Caller must first verify the live adapter identity and driver. No cache
// access for probes without a path. Acquisition never writes a file.
[[nodiscard]] ProfileSource resolveProfile(const topology::Layout& layout, const std::filesystem::path& path,
                                           Profile& result);
// Only after the decoder has published a complete interval.
[[nodiscard]] bool saveProfile(const std::filesystem::path& path, const Profile& profile);
} // namespace procglass::windows::detail::direct
