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
    std::ofstream(path) << "[Desktop]\nMinimizeToTrayOnClose=invalid\nStartMinimizedInTray=false\n";
    return loadPreferences(path) != DesktopPreferences{true, false};
}
