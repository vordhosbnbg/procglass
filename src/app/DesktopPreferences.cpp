#include "app/DesktopPreferences.hpp"
#include <glib.h>

namespace procglass {
namespace fs = std::filesystem;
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
    return preferences;
}
bool savePreferences(const fs::path& path, const DesktopPreferences& preferences) {
    if (g_mkdir_with_parents(path.parent_path().c_str(), 0700) != 0)
        return false;
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    g_key_file_set_boolean(file, "Desktop", "MinimizeToTrayOnClose", preferences.minimizeToTrayOnClose);
    g_key_file_set_boolean(file, "Desktop", "StartMinimizedInTray", preferences.startMinimizedInTray);
    gsize length{};
    g_autofree char* data = g_key_file_to_data(file, &length, nullptr);
    return g_file_set_contents_full(path.c_str(), data, length, G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
}
} // namespace procglass
