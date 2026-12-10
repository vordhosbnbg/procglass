#include "collect/linux/HardwareSampler.hpp"
#include <cmath>
#include <cstdlib>
#include <fstream>

using namespace procglass;
namespace fs = std::filesystem;
using namespace std::chrono_literals;
int main() {
    char dir[] = "/tmp/procglass-gpu-XXXXXX";
    if (!mkdtemp(dir))
        return 1;
    struct Fixture {
        fs::path root;
        ~Fixture() {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    } fixture{dir};
    const auto card = [&](const char* bus, const char* type) {
        const auto root = fixture.root / bus;
        fs::create_directories(root / "power");
        std::ofstream(root / "class") << type;
        std::ofstream(root / "vendor") << "0x1002\n";
        return root;
    };
    const auto second = card("0000:03:00.0", "0x038000");
    const auto first = card("0000:01:00.0", "0x030000");
    card("0000:01:00.1", "0x040300");
    const auto third = card("0000:04:00.0", "0x030200");
    std::ofstream(first / "mem_info_vram_used") << "0\n";
    std::ofstream(first / "mem_info_vram_total") << "8589934592\n";
    std::ofstream(second / "mem_info_vram_used") << "3000\n";
    std::ofstream(third / "mem_info_vram_total") << "512000000\n";
    std::ofstream(third / "mem_info_gtt_used") << "4096\n";
    std::ofstream(first / "gpu_busy_percent") << "0\n";
    std::ofstream(second / "gpu_busy_percent") << "75\n";
    const auto thermal = [](const fs::path& card, int millidegrees) {
        const auto hwmon = card / "hwmon/hwmon0";
        fs::create_directories(hwmon);
        std::ofstream(hwmon / "name") << "amdgpu\n";
        std::ofstream(hwmon / "temp1_input") << millidegrees << '\n';
        std::ofstream(hwmon / "temp2_input") << "99000\n";
    };
    thermal(first, 43500);
    thermal(second, 62000);
    std::vector<GpuAdapter> names;
    GpuSampler sampler(names, fixture.root);
    if (names.size() != 3 || !names[0].label.ends_with("01:00.0") || !names[1].label.ends_with("03:00.0") ||
        !names[0].hasUtilization || !names[1].hasUtilization || names[2].hasUtilization)
        return 1;
    HardwareReading before, after;
    TrackingSources all;
    all.gpuBusy.set();
    all.vram.set();
    Temperatures initialTemperatures;
    sampler.readTemperatures(all, initialTemperatures);
    if (initialTemperatures.gpus[0] != 43.5 || initialTemperatures.gpus[1] != 62 ||
        std::isfinite(initialTemperatures.gpus[2]))
        return 1;
    before.gpu = sampler.read(before.vram, all);
    if (before.vram[0].used != 0 || before.vram[0].total != 8589934592 || before.vram[1].used != 3000 ||
        before.vram[1].total != VramReading::missing || before.vram[2].total != 512000000 ||
        before.vram[2].used != VramReading::missing)
        return 1;
    GpuUsageBatches usage;
    GpuMemorySnapshots clients;
    sampler.readClientUsage(all, usage);
    sampler.readClientMemory(all, clients);
    for (unsigned i = 0; i < names.size(); ++i)
        if (!usage[i].gap || !usage[i].points.empty() || !clients[i].time || clients[i].available ||
            clients[i].complete || !clients[i].clients.empty())
            return 1;
    std::ofstream(first / "gpu_busy_percent") << "100\n";
    std::ofstream(second / "power/runtime_status") << "suspended\n";
    Temperatures suspendedTemperatures;
    sampler.readTemperatures(all, suspendedTemperatures);
    if (suspendedTemperatures.gpus[0] != 43.5 || std::isfinite(suspendedTemperatures.gpus[1]))
        return 1;
    after.gpu = sampler.read(after.vram, all);
    if (after.vram[1].used != VramReading::missing || after.vram[1].total != VramReading::missing)
        return 1;
    const auto interval = hardwareInterval(0ms, 100ms, before, after);
    if (before.gpu.fraction(1) != .75 || after.gpu.fraction(0) != 1 || interval.gpu.fraction(0) != 0 ||
        std::isfinite(interval.gpu.fraction(1)) || std::isfinite(before.gpu.fraction(2)))
        return 1;
    std::ofstream(first / "gpu_busy_percent") << "101\n";
    std::ofstream(second / "power/runtime_status") << "active\n";
    const auto resumed = sampler.read(after.vram, all);
    return std::isfinite(resumed.fraction(0)) || resumed.fraction(1) != .75;
}
