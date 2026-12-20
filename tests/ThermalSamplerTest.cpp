#include "collect/linux/ThermalSampler.hpp"
#include <cmath>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
using namespace std::chrono_literals;
using namespace procglass;
bool thermalSensors() {
    namespace fs = std::filesystem;
    char root[] = "/tmp/procglass-thermal-XXXXXX";
    if (!mkdtemp(root))
        return false;
    struct Fixture {
        fs::path root;
        ~Fixture() {
            std::error_code error;
            fs::remove_all(root, error);
        }
        void write(std::string_view child, std::string_view value) const {
            const auto path = root / child;
            fs::create_directories(path.parent_path());
            std::ofstream(path) << value << '\n';
        }
    } fixture{root};
    fixture.write("hwmon/hwmon0/name", "coretemp");
    fixture.write("hwmon/hwmon0/temp1_label", "Package id 0");
    fixture.write("hwmon/hwmon0/temp1_input", "42000");
    fixture.write("hwmon/hwmon0/temp2_label", "Core 0");
    fixture.write("hwmon/hwmon0/temp2_input", "90000");
    fixture.write("hwmon/hwmon1/name", "k10temp");
    fixture.write("hwmon/hwmon1/temp1_label", "Tctl");
    fixture.write("hwmon/hwmon1/temp1_input", "85000");
    fixture.write("hwmon/hwmon1/temp2_label", "Tdie");
    fixture.write("hwmon/hwmon1/temp2_input", "60000");
    fixture.write("block/nvme0n1/device/hwmon0/name", "nvme");
    fixture.write("block/nvme0n1/device/hwmon0/temp1_input", "37250");
    fixture.write("block/sda/device/hwmon/hwmon0/name", "drivetemp");
    fixture.write("block/sda/device/hwmon/hwmon0/temp1_input", "28000");
    DeviceNames devices{
        "nvme0n1", "", {}, {{"nvme0n1", "nvme0n1", DeviceKind::disk}, {"sda", "sda", DeviceKind::disk}}};
    ThermalSampler sampler;
    sampler.bind(devices, fixture.root);
    TrackingSources tracking;
    tracking.cpuDetails = true;
    tracking.disks.set(0).set(1);
    IoCounters counters;
    counters[0] = DeviceCounters{1, 0, 0};
    counters[1] = DeviceCounters{2, 0, 0};
    const auto receive = [&] {
        const auto until = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < until) {
            const auto results = sampler.pollDisks(tracking, counters, 100ms);
            if (!results.empty())
                return results;
            std::this_thread::sleep_for(2ms);
        }
        return std::span<const ThermalSampler::DiskReading>{};
    };
    const auto initial = receive();
    if (initial.size() != 2 || initial[0].value != 37.25 || std::isfinite(initial[1].value) ||
        initial[0].period != 1s || initial[0].boot <= 0ms || initial[0].awake <= 0ms)
        return false;
    ++counters[1]->written;
    const auto active = receive();
    if (active.size() != 2 || active[1].value != 28)
        return false;
    fixture.write("block/nvme0n1/device/power/runtime_status", "suspended");
    const auto idle = receive();
    if (sampler.readCpu() != 60 || idle.size() != 2 || std::isfinite(idle[0].value) || std::isfinite(idle[1].value))
        return false;

    // A real blocking sysfs substitute. Hold the read open across CPU reads and a remove/re-add.
    const auto input = fixture.root / "block/nvme0n1/device/hwmon0/temp1_input";
    fixture.write("block/nvme0n1/device/power/runtime_status", "active");
    fs::remove(input);
    if (mkfifo(input.c_str(), 0600))
        return false;
    sampler.bind(devices, fixture.root);
    int writer = -1;
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (writer < 0 && std::chrono::steady_clock::now() < until) {
        (void)sampler.pollDisks(tracking, counters, 100ms);
        writer = open(input.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (writer < 0)
            std::this_thread::sleep_for(1ms);
    }
    if (writer < 0)
        return false;
    const bool independent = sampler.pollDisks(tracking, counters, 100ms).empty() && sampler.readCpu() == 60;
    tracking.disks.reset(0);
    sampler.retainDisks(tracking);
    tracking.disks.set(0);
    fs::remove(input);
    const auto written = write(writer, "93000\n", 6);
    close(writer);
    const auto obsolete = receive();
    if (!independent || written != 6 || obsolete.size() != 2 || std::isfinite(obsolete[0].value))
        return false;

    fs::remove_all(fixture.root / "hwmon/hwmon1");
    fixture.write("thermal/thermal_zone0/type", "acpitz");
    fixture.write("thermal/thermal_zone0/temp", "96000");
    fixture.write("thermal/thermal_zone1/type", "x86_pkg_temp");
    fixture.write("thermal/thermal_zone1/temp", "51000");
    sampler.bind(devices, fixture.root);
    if (sampler.readCpu() != 51)
        return false;
    fixture.write("thermal/thermal_zone1/temp", "37000");
    if (sampler.readCpu() != 37)
        return false;
    fixture.write("thermal/thermal_zone1/temp", "invalid");
    return sampler.readCpu() == 42;
}

int main() {
    return thermalSensors() ? 0 : 1;
}
