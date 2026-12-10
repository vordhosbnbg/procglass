#include "app/DesktopPreferences.hpp"
#include <glib.h>

namespace procglass {
namespace fs = std::filesystem;
namespace {
std::optional<std::vector<GraphSpec>> readGraphList(GKeyFile* file, const char* key, std::size_t limit) {
    gsize count{};
    g_autoptr(GError) error = nullptr;
    g_auto(GStrv) rows = g_key_file_get_string_list(file, "Graphs", key, &count, &error);
    if (error)
        return std::nullopt;
    std::vector<GraphSpec> target;
    for (std::size_t i = 0; i < count && target.size() < limit; ++i) {
        const std::string_view text(rows[i]);
        const auto sep = text.find('=');
        const auto label = text.substr(0, sep);
        const auto id = sep == text.npos ? std::string_view{} : text.substr(sep + 1);
        if (id.size() > 8192)
            continue;
        for (auto resource : defaultGraphOrder) {
            if (label != resourceLabel(resource) ||
                (!id.empty() && (resource == Resource::cpu || resource == Resource::memory)))
                continue;
            GraphSpec spec{resource, std::string(id)};
            if (std::ranges::find(target, spec) == target.end())
                target.push_back(std::move(spec));
            break;
        }
    }
    return target;
}

void writeGraphList(GKeyFile* file, const char* key, std::span<const GraphSpec> specs) {
    std::array<std::string, DesktopPreferences::trayPreferenceLimit> encoded;
    std::array<const char*, DesktopPreferences::trayPreferenceLimit> list{};
    const auto count = std::min(specs.size(), list.size());
    for (std::size_t i = 0; i < count; ++i) {
        const auto& spec = specs[i];
        encoded[i] = resourceLabel(spec.resource);
        if (!spec.device.empty())
            encoded[i] += "=" + spec.device;
        list[i] = encoded[i].c_str();
    }
    g_key_file_set_string_list(file, "Graphs", key, list.data(), count);
}
} // namespace

fs::path preferencesPath() {
    return fs::path(g_get_user_config_dir()) / "procglass" / "settings.ini";
}
DesktopPreferences loadPreferences(const fs::path& path) {
    DesktopPreferences preferences;
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (!g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_NONE, nullptr))
        return preferences;
    const auto read = [&](const char* key, bool& value) {
        g_autoptr(GError) error = nullptr;
        const auto saved = g_key_file_get_boolean(file, "Desktop", key, &error);
        if (!error)
            value = saved;
    };
    read("MinimizeToTrayOnClose", preferences.minimizeToTrayOnClose);
    read("StartMinimizedInTray", preferences.startMinimizedInTray);
    const auto readCount = [&](const char* key, int& value) {
        g_autoptr(GError) error = nullptr;
        const auto count = g_key_file_get_integer(file, "Graphs", key, &error);
        if (!error && count >= 0 && count <= 3)
            value = count;
    };
    readCount("PeakLabels", preferences.peakLabels);
    readCount("TemperaturePeakLabels", preferences.temperaturePeakLabels);
    readCount("HoverContributors", preferences.hoverContributors);
    preferences.graphs.rows = readGraphList(file, "Rows", GraphLayout::limit);
    if (auto hidden = readGraphList(file, "TrayHidden", DesktopPreferences::trayPreferenceLimit))
        preferences.hiddenTrayGraphs = std::move(*hidden);
    return preferences;
}
bool savePreferences(const fs::path& path, const DesktopPreferences& preferences) {
    if (g_mkdir_with_parents(path.parent_path().c_str(), 0700) != 0)
        return false;
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    g_key_file_set_boolean(file, "Desktop", "MinimizeToTrayOnClose", preferences.minimizeToTrayOnClose);
    g_key_file_set_boolean(file, "Desktop", "StartMinimizedInTray", preferences.startMinimizedInTray);
    g_key_file_set_integer(file, "Graphs", "PeakLabels", preferences.peakLabels);
    g_key_file_set_integer(file, "Graphs", "TemperaturePeakLabels", preferences.temperaturePeakLabels);
    g_key_file_set_integer(file, "Graphs", "HoverContributors", preferences.hoverContributors);
    if (preferences.graphs.rows)
        writeGraphList(file, "Rows", *preferences.graphs.rows);
    else
        g_key_file_remove_key(file, "Graphs", "Rows", nullptr);
    writeGraphList(file, "TrayHidden", preferences.hiddenTrayGraphs);
    gsize length{};
    g_autofree char* data = g_key_file_to_data(file, &length, nullptr);
    return g_file_set_contents_full(path.c_str(), data, length, G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
}
} // namespace procglass
