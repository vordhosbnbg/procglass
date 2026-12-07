#include "app/DesktopPreferences.hpp"
#include <cstdlib>
#include <fstream>

using namespace procglass;
int main() {
    char dir[] = "/tmp/procglass-preferences-XXXXXX";
    if (!mkdtemp(dir))
        return 1;
    struct Fixture {
        std::filesystem::path root;
        ~Fixture() {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } fixture{dir};
    const auto path = fixture.root / "procglass" / "settings.ini";
    if (loadPreferences(path) != DesktopPreferences{} || std::filesystem::exists(path))
        return 1;
    for (bool close : {false, true})
        for (bool start : {false, true}) {
            const DesktopPreferences wanted{close, start};
            if (!savePreferences(path, wanted) || loadPreferences(path) != wanted)
                return 1;
        }
    DesktopPreferences custom;
    custom.graphs.rows.emplace(std::initializer_list<GraphSpec>{
        {Resource::network, "a;b=1"}, {Resource::memory, {}}, {Resource::disk, "disk-a"}});
    if (!savePreferences(path, custom) || loadPreferences(path) != custom)
        return 1;
    for (int count = 0; count <= 3; ++count) {
        custom.peakLabels = count;
        custom.hoverContributors = 3 - count;
        if (!savePreferences(path, custom) || loadPreferences(path) != custom)
            return 1;
    }
    for (auto invalid : {"-1", "4", "bad"}) {
        std::ofstream(path) << "[Graphs]\nPeakLabels=" << invalid << "\nHoverContributors=" << invalid << '\n';
        if (loadPreferences(path) != DesktopPreferences{})
            return 1;
    }
    custom.graphs.rows->clear();
    if (!savePreferences(path, custom) || loadPreferences(path) != custom)
        return 1;
    std::ofstream(path) << "[Desktop]\nMinimizeToTrayOnClose=invalid\nStartMinimizedInTray=false\n";
    return loadPreferences(path) != DesktopPreferences{true, false};
}
