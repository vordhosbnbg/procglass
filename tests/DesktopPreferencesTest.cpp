#include "app/DesktopPreferences.hpp"
#include <fstream>
#include <random>

using namespace procglass;
int main() {
    namespace fs = std::filesystem;
    std::random_device random;
    const auto root = fs::temp_directory_path() / ("procglass-preferences-" + std::to_string(random()));
    if (!fs::create_directory(root))
        return 1;
    const auto path = root / fs::path{u8"ProcGlass 設定"} / "settings.ini";
    struct Fixture {
        fs::path root, file;
        ~Fixture() {
            std::error_code error;
            fs::remove(file, error);
            fs::remove(file.parent_path(), error);
            fs::remove(root, error);
        }
    } fixture{root, path};
    if (loadPreferences(path) != DesktopPreferences{} || std::filesystem::exists(path))
        return 1;
    for (bool close : {false, true})
        for (bool start : {false, true}) {
            const DesktopPreferences wanted{close, start};
            if (!savePreferences(path, wanted) || loadPreferences(path) != wanted)
                return 1;
        }
    DesktopPreferences custom;
#ifdef _WIN32
    if (loadPreferences(path).fastWindowsWorkloads)
        return 1;
    if (loadPreferences(path).nvidiaCounters)
        return 1;
#ifdef PROCGLASS_WINDOWS_NVIDIA
    custom.nvidiaCounters = true;
#endif
    custom.fastWindowsWorkloads = true;
    if (!savePreferences(path, custom) || loadPreferences(path) != custom)
        return 1;
    std::ofstream(path) << "[Desktop]\nFastWorkloads=invalid\nNvidiaCounters=invalid\nNvidiaDirectCounters=invalid\n";
    if (loadPreferences(path).fastWindowsWorkloads || loadPreferences(path).nvidiaCounters)
        return 1;
#ifdef PROCGLASS_WINDOWS_DIRECT
    std::ofstream(path) << "[Desktop]\nNvidiaCounters=true\n";
#else
    std::ofstream(path) << "[Desktop]\nNvidiaDirectCounters=true\n";
#endif
    if (loadPreferences(path).fastWindowsWorkloads || loadPreferences(path).nvidiaCounters)
        return 1;
#endif
#ifdef __linux__
    if (!loadPreferences(path).nvidiaCounters)
        return 1;
    custom.nvidiaCounters = false;
    if (!savePreferences(path, custom) || loadPreferences(path).nvidiaCounters)
        return 1;
    std::ofstream(path) << "[Desktop]\nNvidiaCounters=bad\n";
    if (!loadPreferences(path).nvidiaCounters)
        return 1;
#endif
    custom.graphs.rows.emplace(std::initializer_list<GraphSpec>{{Resource::network, "a;b=1"},
                                                                {Resource::memory, {}},
                                                                {Resource::disk, "disk-a"},
                                                                {Resource::disk, "windows-disk:device\\path"}});
    if (!savePreferences(path, custom) || loadPreferences(path) != custom)
        return 1;
    if (!custom.trayEnabled(Resource::disk, "disk-a"))
        return 1;
    custom.toggleTray(Resource::disk, "disk-a");
    custom.toggleTray(Resource::gpu, {});
    custom.toggleTray(Resource::network, "a;b=1");
    std::ranges::reverse(*custom.graphs.rows);
    if (!savePreferences(path, custom))
        return 1;
    auto restored = loadPreferences(path);
    if (restored != custom || restored.trayEnabled(Resource::disk, "disk-a") ||
        !restored.trayEnabled(Resource::disk, "disk-b") || restored.trayEnabled(Resource::gpu, {}) ||
        !restored.trayEnabled(Resource::gpu, "gpu-a") || restored.trayEnabled(Resource::network, "a;b=1"))
        return 1;
    restored.toggleTray(Resource::disk, "disk-a");
    if (!savePreferences(path, restored) || !loadPreferences(path).trayEnabled(Resource::disk, "disk-a"))
        return 1;
    for (int count = 0; count <= 3; ++count)
        for (int thermal = 0; thermal <= 3; ++thermal) {
            custom.peakLabels = count;
            custom.temperaturePeakLabels = thermal;
            custom.hoverContributors = 3 - count;
            if (!savePreferences(path, custom) || loadPreferences(path) != custom)
                return 1;
        }
    std::ofstream(path) << "[Graphs]\nPeakLabels=0\n";
    const auto legacy = loadPreferences(path);
    if (legacy.peakLabels != 0 || legacy.temperaturePeakLabels != 1)
        return 1;
    for (auto invalid : {"-1", "4", "bad"}) {
        std::ofstream(path) << "[Graphs]\nPeakLabels=" << invalid << "\nTemperaturePeakLabels=" << invalid
                            << "\nHoverContributors=" << invalid << '\n';
        if (loadPreferences(path) != DesktopPreferences{})
            return 1;
    }
    custom.graphs.rows->clear();
    if (!savePreferences(path, custom) || loadPreferences(path) != custom)
        return 1;
    std::ofstream(path) << "[Desktop]\nMinimizeToTrayOnClose=invalid\nStartMinimizedInTray=false\n";
    return loadPreferences(path) != DesktopPreferences{true, false};
}
