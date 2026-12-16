#pragma once
#include "core/GraphLayout.hpp"
#include <filesystem>

namespace procglass {
struct DesktopPreferences {
    static constexpr auto trayPreferenceLimit = GraphLayout::limit * 4;
    bool minimizeToTrayOnClose{true};
    bool startMinimizedInTray{true};
    GraphLayout graphs{};
    int peakLabels{1};
    int temperaturePeakLabels{1};
    int hoverContributors{3};
    std::vector<GraphSpec> hiddenTrayGraphs{};
#ifdef _WIN32
    bool nvidiaCounters{};
#else
    bool nvidiaCounters{true};
#endif
    bool fastWindowsWorkloads{};
    [[nodiscard]] bool trayEnabled(Resource resource, std::string_view device) const {
        return std::ranges::none_of(hiddenTrayGraphs, [&](const GraphSpec& spec) {
            return spec.resource == resource && spec.device == device;
        });
    }
    void toggleTray(Resource resource, std::string_view device) {
        if (std::erase_if(hiddenTrayGraphs,
                          [&](const GraphSpec& spec) { return spec.resource == resource && spec.device == device; }))
            return;
        if (hiddenTrayGraphs.size() == trayPreferenceLimit)
            hiddenTrayGraphs.erase(hiddenTrayGraphs.begin());
        hiddenTrayGraphs.push_back({resource, std::string(device)});
    }
    bool operator==(const DesktopPreferences&) const = default;
};

[[nodiscard]] std::filesystem::path preferencesPath();
[[nodiscard]] DesktopPreferences loadPreferences(const std::filesystem::path& path);
[[nodiscard]] bool savePreferences(const std::filesystem::path& path, const DesktopPreferences& preferences);
} // namespace procglass
