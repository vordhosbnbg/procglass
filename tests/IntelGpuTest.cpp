#include "collect/linux/IntelGpu.hpp"
#include "collect/CpuCapture.hpp"
#include "collect/linux/GpuSampler.hpp"
#include "core/HardwareSummary.hpp"
#include <fcntl.h>
#include <fstream>
#include <unistd.h>

using namespace procglass;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace {
fs::path pmus;
unsigned opens{};
int openEvent(unsigned type, std::uint64_t config, int cpu) {
    ++opens;
    if (cpu != 3)
        return -1;
    return open((pmus / std::to_string(type) / std::to_string(config)).c_str(), O_RDONLY | O_CLOEXEC);
}

void event(const char* pmu, unsigned type, const char* name, unsigned code, const char* unit, const char* factor,
           std::array<std::uint64_t, 4> values) {
    auto root = pmus / pmu;
    fs::create_directories(root / "events");
    std::ofstream(root / "type") << type << '\n';
    std::ofstream(root / "cpumask") << "3\n";
    auto file = root / "events" / name;
    std::ofstream(file) << (factor ? "event=" : "config=") << "0x" << std::hex << code << '\n';
    std::ofstream(file.string() + ".unit") << unit;
    if (factor)
        std::ofstream(file.string() + ".scale") << factor;
    fs::create_directories(pmus / std::to_string(type));
    std::ofstream counts(pmus / std::to_string(type) / std::to_string(code), std::ios::binary);
    std::uint64_t enabled{};
    for (auto v : values) {
        enabled += 100000000;
        const std::uint64_t fields[]{v, enabled, enabled - (enabled >= 400000000 ? 1 : 0)};
        counts.write(reinterpret_cast<const char*>(fields), sizeof(fields));
    }
}

bool checkCounters(const fs::path& card, const fs::path& gt) {
    event("i915", 11, "rcs0-busy", 0, "ns", nullptr, {20, 75000020, 5, 6});
    event("i915", 11, "bcs0-busy", 4096, "ns", nullptr, {0, 0, 101000000, 101000000});
    event("i915", 11, "vcs0-busy", 8192, "ns", nullptr, {0, 50000000, 200000000, 200000000});
    event("i915", 11, "vecs0-busy", 12288, "ns", nullptr, {0, 25000000, 50000000, 75000000});
    event("uncore_imc", 12, "gt_requests", 3, "MiB", "6.103515625e-5", {1, 21, 21, 22});
    event("power", 20, "energy-gpu", 4, "Joules", "0.125", {3, 5, 17, 18});
    GpuAdapter adapter;
    auto gpu = IntelGpu::discover(card, adapter, pmus, openEvent);
    if (!gpu || !adapter.hasUtilization || adapter.monitor != GpuMonitor::engines || opens != 6)
        return false;
    const auto first = gpu->read(false);
    if (std::isfinite(first.value(Metric::gpuBusy)) || std::isfinite(first.sleep) || first.clockMHz != 0)
        return false;
    std::ofstream(gt / "rps_act_freq_mhz") << 1200;
    const auto second = gpu->read(false);
    if (second.engines != std::array{.75f, 0.f, .5f, .25f} || second.value(Metric::gpuBusy) != .75 ||
        second.watts != 2.5 || second.bytesPerSecond != 12800 || second.sleep != 0 || second.clockMHz != 1200)
        return false;
    std::ofstream(gt / "rc6_residency_ms") << 1000000;
    std::ofstream(gt / "rps_act_freq_mhz") << "invalid";
    const auto third = gpu->read(false);
    if (std::isfinite(third.engines[0]) || third.engines[1] != 1 || std::isfinite(third.engines[2]) ||
        third.engines[3] != .25 || std::isfinite(third.sleep) || third.watts != 15 || third.bytesPerSecond != 0 ||
        std::isfinite(third.clockMHz))
        return false;
    const auto multiplexed = gpu->read(false);
    if (std::isfinite(multiplexed.value(Metric::gpuBusy)) || std::isfinite(multiplexed.watts) ||
        std::isfinite(multiplexed.bytesPerSecond) || multiplexed.sleep != 0)
        return false;
    const auto failed = gpu->read(true);
    if (std::isfinite(failed.watts) || std::isfinite(failed.sleep))
        return false;
    gpu->stop();
    if (std::isfinite(gpu->read(false).watts) || opens != 12 || gpu->read(false).watts != 2.5)
        return false;
    std::ofstream(pmus / "power/cpumask") << "0,4";
    std::ofstream(pmus / "uncore_imc/events/gt_requests.unit") << "bytes";
    std::ofstream(pmus / "i915/events/bcs0-busy") << "config=0x1000,extra=1";
    auto partial = IntelGpu::discover(card, adapter, pmus, openEvent);
    if (!partial || opens != 15)
        return false;
    (void)partial->read(false);
    auto reading = partial->read(false);
    return reading.engines[0] == .75 && !std::isfinite(reading.engines[1]) && !std::isfinite(reading.bytesPerSecond) &&
           !std::isfinite(reading.watts);
}

bool checkCapture() {
    CpuCapture capture({"", "", {{"Other", true}, {"Intel", true, "slot", GpuMonitor::engines}}});
    HardwareReading sample;
    sample.gpu.percent[0] = 50;
    auto& activity = sample.activity[1].emplace();
    activity.clockMHz = 200;
    capture.observe(0ms, 0ms, {}, sample);
    activity.clockMHz = 1200;
    activity.engines[2] = .75;
    activity.watts = 0;
    capture.observe(100ms, 100ms, {}, sample);
    CpuSnapshot reader;
    capture.snapshot().publishTo(reader, false, true);
    const auto& h = reader.hardware;
    const auto clock = summarizeHardware(h, Metric::gpuClock, 0ms, 100ms, 1);
    if (clock.start != 200 || clock.end != 1200 || h.valueAt(Metric::gpuBusy, 10ms, 1) != .75 ||
        h.valueAt(Metric::gpuVideo, 10ms, 1) != .75 || h.valueAt(Metric::gpuPower, 10ms, 1) != 0 ||
        std::isfinite(h.valueAt(Metric::gpuClock, 10ms, 0)) || h.valueAt(Metric::gpuBusy, 10ms, 0) != .5)
        return false;
    capture.retainSources({});
    capture.observe(200ms, 200ms, {}, sample);
    activity.clockMHz = GpuActivity::missing;
    capture.observe(300ms, 300ms, {}, sample);
    capture.observe(400ms, 350ms, {}, sample);
    const auto& live = capture.snapshot().hardware;
    if (summarizeHardware(live, Metric::gpuVideo, 0ms, 400ms, 1).covered != 200ms ||
        summarizeHardware(live, Metric::gpuClock, 0ms, 400ms, 1).covered != 100ms)
        return false;
    capture.observe(301s, 301s, {}, sample);
    return !live.activityAt(1, 10ms) && h.activityAt(1, 10ms);
}
} // namespace

int main() {
    char dir[] = "/tmp/procglass-intel-XXXXXX";
    if (!mkdtemp(dir))
        return 1;
    struct Fixture {
        fs::path root;
        ~Fixture() {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    } fixture{dir};
    pmus = fixture.root / "events";
    const auto pci = fixture.root / "pci";
    const auto card = pci / "0000:00:02.0";
    const auto gt = card / "drm/card7/gt/gt0";
    fs::create_directories(gt);
    fs::create_directories(card / "power");
    fs::create_symlink("/drivers/i915", card / "driver");
    std::ofstream(card / "class") << "0x030000";
    std::ofstream(card / "vendor") << "0x8086";
    std::ofstream(gt / "rps_RP0_freq_mhz") << 1200;
    std::ofstream(gt / "rps_act_freq_mhz") << 0;
    std::ofstream(gt / "rc6_residency_ms") << 1;
    std::vector<GpuAdapter> adapters;
    GpuSampler sampler(adapters, pci, pmus);
    if (adapters.size() != 1 || adapters[0].hasUtilization || adapters[0].monitor != GpuMonitor::clock ||
        adapters[0].maxClockMHz != 1200)
        return 1;
    TrackingSources track;
    track.gpuBusy.set(0);
    HardwareReading sample;
    sampler.read(sample, track);
    if (!sample.activity[0] || sample.activity[0]->clockMHz != 0 || std::isfinite(sample.gpu.fraction(0)) ||
        sample.vram[0].used != VramReading::missing)
        return 1;
    std::ofstream(card / "power/runtime_status") << "suspended";
    sampler.read(sample, track);
    if (!sample.activity[0] || std::isfinite(sample.activity[0]->clockMHz))
        return 1;
    sampler.read(sample, {});
    if (sample.activity[0] || !checkCounters(card, gt) || !checkCapture())
        return 1;
    fs::remove(card / "driver");
    fs::create_symlink("/drivers/xe", card / "driver");
    GpuSampler unsupported(adapters, pci, pmus);
    return adapters[0].monitor != GpuMonitor::standard;
}
