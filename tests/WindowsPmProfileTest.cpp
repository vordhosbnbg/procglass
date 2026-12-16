#include "collect/windows/Recorder.hpp"

#include "collect/windows/NvidiaDirectProfile.hpp"

#include <fstream>
#include <random>

using namespace procglass::windows::detail::direct;
namespace fs = std::filesystem;
namespace {
bool offline(const fs::path& path) {
    Profile first, second;
    const auto& layout = topology::expectedLayout;
    if (resolveProfile(layout, path, first) != ProfileSource::generated || !first.approved() || fs::exists(path))
        return false;
    if (!saveProfile(path, first) || fs::file_size(path) > 65536 ||
        resolveProfile(layout, path, second) != ProfileSource::cached || !second.approved())
        return false;
    auto wrong = layout;
    std::swap(wrong.mapping[0], wrong.mapping[2]);
    if (resolveProfile(wrong, path, second) != ProfileSource::rejected)
        return false;
    second.operations[124].value ^= 1;
    if (second.approved() || saveProfile(path, second))
        return false;
    second = first;
    ++second.requests[22].count;
    if (second.approved() || saveProfile(path, second) || resolveProfile(layout, path, second) != ProfileSource::cached)
        return false;

    // Damage the encrypted record, then exercise replacement and size bounds.
    {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekg(-1, std::ios::end);
        const auto last = file.get();
        file.seekp(-1, std::ios::end);
        if (!file.put(static_cast<char>(last ^ 1)))
            return false;
    }
    if (resolveProfile(layout, path, second) != ProfileSource::generated || !second.approved() ||
        !saveProfile(path, second) || resolveProfile(layout, path, first) != ProfileSource::cached)
        return false;
    for (auto size : {0, 17, 65537}) {
        fs::resize_file(path, size);
        if (resolveProfile(layout, path, second) != ProfileSource::generated || !second.approved())
            return false;
    }
    return resolveProfile(layout, {}, first) == ProfileSource::generated && !saveProfile({}, first);
}

// Explicit opt-in only. Start two independent short sessions in a private
// temporary directory. No settings, tray, sustained workload or power events.
bool live(const fs::path& path) {
    using procglass::windows::Recorder;
    fs::file_time_type modified;
    for (int pass = 0; pass < 2; ++pass) {
        auto recorder = Recorder::start(false, {}, {}, false, nullptr, path);
        if (!recorder)
            return false;
        (*recorder)->setNvidiaCounters(true);
        const auto deadline = GetTickCount64() + 3000;
        while (!(*recorder)->statistics().nvidiaActive && GetTickCount64() < deadline)
            Sleep(25);
        if (!(*recorder)->statistics().nvidiaActive)
            return false;
        recorder->reset();
        Profile profile;
        if (resolveProfile(topology::expectedLayout, path, profile) != ProfileSource::cached)
            return false;
        if (pass && modified != fs::last_write_time(path))
            return false;
        modified = fs::last_write_time(path);
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    const auto root = fs::temp_directory_path() / ("procglass-profile-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(root))
        return 1;
    const auto path = root / "profile.bin";
    const bool success = argc == 1 ? offline(path) : argc == 2 && std::string_view(argv[1]) == "--live" && live(path);
    std::error_code error;
    fs::remove(path, error);
    return success && fs::remove(root, error) ? 0 : 1;
}
