#include "collect/windows/GpuSampler.hpp"
#include "collect/windows/Recorder.hpp"
#include "collect/windows/WddmClients.hpp"

#include "collect/windows/NvidiaDirectProfile.hpp"

#include <fstream>
#include <random>

using namespace procglass::windows::detail::direct;
namespace fs = std::filesystem;
namespace {
bool offline(const fs::path& path) {
    Profile first, second;
    Target target{1,         2,     3, 4,     5,    6,    0,   {"GPU-synthetic"},
                  {"bios1"}, 0x170, 2, 10240, 2100, 9501, 384, topology::expectedLayout};
    if (target.executionRate() != 21504000000000. || target.bandwidthRate() != 912096000000.)
        return false;
    if (resolveProfile(target, path, first) != ProfileSource::generated || !first.approved() || fs::exists(path))
        return false;
    if (!saveProfile(target, path, first) || fs::file_size(path) > 65536 ||
        resolveProfile(target, path, second) != ProfileSource::cached || !second.approved())
        return false;
    for (auto mutate :
         {+[](Target& t) { ++t.driver; }, +[](Target& t) { ++t.device; }, +[](Target& t) { ++t.subsystem; },
          +[](Target& t) { ++t.bus; }, +[](Target& t) { ++t.uuid[5]; }, +[](Target& t) { ++t.bios[4]; },
          +[](Target& t) { ++t.smMHz; }, +[](Target& t) { ++t.memoryMHz; }}) {
        auto other = target;
        mutate(other);
        if (resolveProfile(other, path, second) != ProfileSource::generated || !second.approved())
            return false;
    }
    auto wrong = target;
    wrong.implementation = 4;
    if (resolveProfile(wrong, path, second) != ProfileSource::rejected)
        return false;
    wrong = target;
    std::swap(wrong.layout.mapping[0], wrong.layout.mapping[2]);
    if (resolveProfile(wrong, path, second) != ProfileSource::rejected)
        return false;
    second.operations[124].value ^= 1;
    if (second.approved() || saveProfile(target, path, second))
        return false;
    second = first;
    ++second.requests[22].count;
    if (second.approved() || saveProfile(target, path, second) ||
        resolveProfile(target, path, second) != ProfileSource::cached)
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
    if (resolveProfile(target, path, second) != ProfileSource::generated || !second.approved() ||
        !saveProfile(target, path, second) || resolveProfile(target, path, first) != ProfileSource::cached)
        return false;
    for (auto size : {0, 17, 65537}) {
        fs::resize_file(path, size);
        if (resolveProfile(target, path, second) != ProfileSource::generated || !second.approved())
            return false;
    }
    return resolveProfile(target, {}, first) == ProfileSource::generated && !saveProfile(target, {}, first);
}

// Explicit opt-in only. Start two independent short sessions in a private
// temporary directory. No settings, tray, sustained workload or power events.
bool live(const fs::path& path) {
    using procglass::windows::Recorder;
    std::vector<procglass::GpuAdapter> adapters;
    procglass::windows::GpuSampler gpu(adapters);
    const auto ids = procglass::windows::WddmClients(gpu).adapters();
    if (adapters.size() != 1)
        return false;
    Target target;
    {
        Device device;
        if (!identify(device, ids[0], adapters[0].id, target))
            return false;
    }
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
        if (resolveProfile(target, path, profile) != ProfileSource::cached)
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
