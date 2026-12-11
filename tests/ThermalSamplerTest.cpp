#include "collect/linux/ThermalSampler.hpp"
#include <cmath>
#include <cstdlib>
#include <fstream>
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
    Temperatures initial, active, idle;
    sampler.readDisks(tracking, counters, initial);
    ++counters[1]->written;
    sampler.readDisks(tracking, counters, active);
    fixture.write("block/nvme0n1/device/power/runtime_status", "suspended");
    sampler.readDisks(tracking, counters, idle);
    if (sampler.readCpu() != 60 || initial.disks[0] != 37.25 || std::isfinite(initial.disks[1]) ||
        active.disks[1] != 28 || std::isfinite(idle.disks[0]) || std::isfinite(idle.disks[1]))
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
