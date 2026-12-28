#include "collect/linux/IntelGpu.hpp"
#include "collect/CpuCapture.hpp"
#include "collect/linux/GpuSampler.hpp"
#include "collect/linux/IntelFeed.hpp"
#include "collect/linux/IntelMemory.hpp"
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

bool independentReaders() {
    IntelRates fast, slow;
    IntelSample sample{.awakeNs = 100000000,
                       .bytesPerRequest = 64,
                       .joulesPerTick = .25,
                       .sleepMs = 10,
                       .clockMHz = 600,
                       .opened = 49,
                       .measured = 49};
    sample.counters[0] = sample.counters[4] = sample.counters[5] = {0, 100000000, 100000000};
    (void)fast.observe(sample);
    (void)slow.observe(sample);
    sample.awakeNs += 100000000;
    sample.sleepMs += 20;
    sample.counters[0] = {50000000, 200000000, 200000000};
    sample.counters[4] = {5, 200000000, 200000000};
    sample.measured &= ~IntelSample::power;
    const auto first = fast.observe(sample);
    if (first.engines[0] != .5 || first.bytesPerSecond != 3200 || first.sleep != .2f || std::isfinite(first.watts))
        return false;
    sample.awakeNs += 100000000;
    sample.sleepMs += 40;
    sample.counters[0] = {50000000, 300000000, 300000000};
    sample.counters[4] = {20, 300000000, 300000000};
    sample.counters[5] = {2, 300000000, 300000000};
    sample.measured = sample.opened;
    const auto second = fast.observe(sample);
    const auto combined = slow.observe(sample);
    return second.engines[0] == 0 && !std::isfinite(second.watts) && combined.engines[0] == .25 &&
           combined.bytesPerSecond == 6400 && combined.watts == 2.5 && combined.sleep == .3f;
}

bool helperCapture() {
    DeviceNames devices{
        "", "", {{"Other", true, "0000:01:00.0"}, {"Intel", false, "0000:00:02.0", GpuMonitor::clock, 1200}}};
    CpuCapture capture(devices);
    IntelFeed feed(devices.gpus);
    TrackingSources track;
    track.gpuBusy.set(0);
    if (feed.request(track, 0ms, 100ms))
        return false;
    track.gpuBusy.set(1);
    if (feed.tracksMemory(track))
        return false;
    track.vram.set(1);
    if (!feed.tracksMemory(track) || IntelFeed({}).tracksMemory(track))
        return false;
    auto direct = devices;
    direct.gpus[1].monitor = GpuMonitor::engines;
    if (IntelFeed(direct.gpus).request(track, 0ms, 100ms) || !IntelFeed(direct.gpus).tracksMemory(track))
        return false;
    const auto sample = [&](Milliseconds time, Milliseconds awake, unsigned count) {
        IntelSample reply{.bootNs = static_cast<std::uint64_t>((time + 30s).count()) * 1000000,
                          .awakeNs = static_cast<std::uint64_t>((awake + 10s).count()) * 1000000,
                          .clockMHz = 900,
                          .opened = 4,
                          .measured = 4};
        reply.counters[2] = {count * 25000000u, count * 100000000u, count * 100000000u};
        feed.receive(capture, reply, 30s, 10s, time - 2ms, time + 5ms, awake + 5ms);
    };
    if (feed.request(track, 0ms, 500ms) != collector::intelGpu)
        return false;
    sample(2ms, 2ms, 1);
    if (!feed.active() || feed.request(track, 100ms, 500ms) != collector::keepIntelGpu ||
        feed.request(track, 500ms, 500ms) != collector::intelGpu)
        return false;
    sample(502ms, 502ms, 6);
    CpuSnapshot reader, tray;
    capture.snapshot().publishTo(reader, true);
    capture.snapshot().publishTo(tray, false, true);
    const auto& h = reader.hardware;
    const auto* observed = h.activityAt(1, 500ms);
    if (!observed || observed->begin != 2ms || observed->end != 502ms || observed->activity.engines[2] != .25 ||
        h.activityAt(1, 502ms) || h.liveActivity(1, 503ms) != observed || h.liveActivity(1, 1002ms) ||
        h.timedActivity() != 1 || h.hasActivity(0) || !reader.devices.gpus[1].hasUtilization ||
        tray.devices.gpus[1].monitor != GpuMonitor::engines || tray.hardware.valueAt(Metric::gpuBusy, 100ms, 1) != .25)
        return false;
    if (feed.request(track, 600ms, 100ms) != collector::intelGpu)
        return false;
    sample(602ms, 502ms, 7); // Simulated suspend.
    if (capture.snapshot().hardware.activityAt(1, 550ms) || feed.request(track, 700ms, 100ms) != collector::intelGpu)
        return false;
    feed.retain({}, capture);
    sample(702ms, 602ms, 8); // In-flight reply after tracking stopped.
    capture.snapshot().publishTo(tray, false, true);
    if (feed.active() || tray.devices.gpus[1].monitor != GpuMonitor::clock || tray.hardware.liveActivity(1, 600ms) ||
        feed.request(track, 800ms, 100ms) != collector::intelGpu)
        return false;
    sample(802ms, 702ms, 9);
    if (feed.request(track, 900ms, 100ms) != collector::intelGpu)
        return false;
    sample(902ms, 802ms, 10);
    feed.reset(capture);
    const auto& live = capture.snapshot().hardware;
    if (live.activityAt(1, 750ms) || live.valueAt(Metric::gpuBusy, 850ms, 1) != .25 || h.activityAt(1, 850ms) ||
        feed.request(track, 1000ms, 100ms) != collector::intelGpu)
        return false;
    feed.receive(capture, IntelSample{.bootNs = 30000000000, .awakeNs = 10000000000, .opened = 1}, 30s, 10s, 1s, 1010ms,
                 910ms);
    if (feed.active() || feed.request(track, 1100ms, 100ms) != collector::intelGpu)
        return false;
    feed.receive(capture, {}, 30s, 10s, 1100ms, 1110ms, 1010ms);
    HardwareReading local;
    local.activity[1].emplace().clockMHz = 450;
    capture.observe(1200ms, 1100ms, {}, local);
    capture.observe(1300ms, 1200ms, {}, local);
    return !feed.active() && !live.activityAt(1, 1100ms) && live.valueAt(Metric::gpuClock, 1250ms, 1) == 450 &&
           reader.devices.gpus[1].monitor == GpuMonitor::engines;
}

bool checkClientMemory(const fs::path& root) {
    constexpr auto bus = "0000:00:02.0";
    IntelMemory memory;
    GpuMemorySnapshot output;
    const auto sample = [&](std::span<const unsigned> candidates = {}) {
        memory.sample(bus, output, candidates, root.c_str());
    };
    sample();
    if (output.available || output.complete || !output.clients.empty())
        return false;
    const auto client = [&](unsigned pid, unsigned fd, unsigned id, const char* value,
                            const char* device = "0000:00:02.0") {
        const auto task = root / std::to_string(pid);
        fs::create_directories(task / "fd");
        fs::create_directories(task / "fdinfo");
        fs::create_symlink("/dev/dri/renderD128", task / "fd" / std::to_string(fd));
        std::ofstream(task / "fdinfo" / std::to_string(fd))
            << "drm-driver: i915\ndrm-client-id: " << id << "\ndrm-pdev: " << device
            << "\ndrm-resident-stolen-system0: 128 MiB\ndrm-total-system0: 100 MiB\ndrm-resident-system0:\t" << value
            << "\n";
    };
    client(31, 0, 1, "32 MiB");
    client(31, 3, 1, "32 MiB");
    client(31, 4, 2, "512 KiB");
    client(31, 5, 3, "5 MiB", "0000:04:00.0");
    client(32, 0, 4, "0");
    client(32, 1, 5, "12 MB");
    client(32, 2, 6, "18446744073709551615 KiB");
    sample();
    if (!output.available || output.complete || output.omitted != 2 || output.clients.size() != 2 ||
        output.clients[0].pid != 31 || output.clients[0].amount != 32.5 * 1048576 || output.clients[1].pid != 32 ||
        output.clients[1].amount != 0)
        return false;
    // Only the named processes should be visited, even when others have valid records.
    sample(std::array{31u, 404u});
    if (output.omitted || output.complete || !output.available || output.clients.size() != 1 ||
        output.clients.front().pid != 31 || output.clients.front().amount != 32.5 * 1048576)
        return false;
    sample(std::array{404u});
    if (output.available || !output.clients.empty())
        return false;
    client(32, 3, 1, "32 MiB");
    sample(std::array{32u, 31u});
    if (output.clients.size() != 3 || output.clients[0].pid != 0 || output.clients[0].amount != 32 * 1048576 ||
        output.clients[1].amount != 512 * 1024)
        return false;
    fs::remove_all(root / "31");
    sample(std::array{31u, 32u});
    if (output.clients.size() != 1 || output.clients[0].pid != 32 || output.clients[0].amount != 32 * 1048576)
        return false;
    // A missing hint batch must rediscover a new client and a reused descriptor.
    fs::remove(root / "32/fd/3");
    client(32, 3, 7, "8 MiB");
    client(33, 5, 8, "4 MiB");
    sample();
    if (output.clients.size() != 2 || output.clients[0].amount != 8 * 1048576 ||
        output.clients[1].amount != 4 * 1048576)
        return false;
    fs::remove(root / "32/fd/3");
    client(32, 3, 7, "32 MiB");
    sample(std::array{32u});
    return output.clients.size() == 1 && output.clients[0].pid == 32 && output.clients[0].amount == 32 * 1048576;
}

bool checkResidentHistory() {
    CpuCapture capture;
    capture.observeGpuResident(1, 100ms, 100ms, 1000, 2s);
    capture.observeGpuResident(1, 2100ms, 2100ms, 2000, 2s);
    CpuSnapshot tray;
    capture.snapshot().publishTo(tray, false, true);
    capture.observeGpuResident(1, 4100ms, 3100ms, 3000, 2s);
    capture.retainSources({});
    const auto& h = capture.snapshot().hardware;
    if (std::isfinite(h.latestGpuResident(1).value) || std::isfinite(h.valueAt(Metric::gpuResident, 3s, 1)) ||
        std::isfinite(h.valueAt(Metric::vramUsed, 1s, 1)) || std::isfinite(h.valueAt(Metric::gpuResident, 1s, 0)))
        return false;
    capture.observeGpuResident(1, 6100ms, 5100ms, 4000, 2s);
    capture.observeGpuResident(1, 8100ms, 7100ms, 0, 2s);
    const auto window = summarizeHardware(h, Metric::gpuResident, 6100ms, 8100ms, 1);
    return window.start == 4000 && window.end == 0 && window.covered == 2s &&
           !std::isfinite(h.valueAt(Metric::gpuResident, 5s, 1)) && tray.hardware.latestGpuResident(1).value == 2000 &&
           tray.hardware.valueAt(Metric::gpuResident, 1s, 1) == 1000;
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
    if (!helperCapture() || !independentReaders() || !checkClientMemory(fixture.root / "proc") ||
        !checkResidentHistory())
        return 1;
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
