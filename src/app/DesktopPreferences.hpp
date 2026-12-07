#pragma once
#include "core/GraphLayout.hpp"
#include <filesystem>

namespace procglass {
struct DesktopPreferences {
    bool minimizeToTrayOnClose{true};
    bool startMinimizedInTray{true};
    GraphLayout graphs{};
    bool operator==(const DesktopPreferences&) const = default;
};

[[nodiscard]] std::filesystem::path preferencesPath();
[[nodiscard]] DesktopPreferences loadPreferences(const std::filesystem::path& path);
[[nodiscard]] bool savePreferences(const std::filesystem::path& path, const DesktopPreferences& preferences);
} // namespace procglass
