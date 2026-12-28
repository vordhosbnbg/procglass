#include "collect/linux/IntelGpu.hpp"
#include "collect/linux/Clock.hpp"
#include "collect/linux/ProcFiles.hpp"
#include <linux/perf_event.h>
#include <sys/syscall.h>

namespace procglass {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono;
int openCounter(unsigned type, std::uint64_t config, int cpu) {
    perf_event_attr attr{};
    attr.size = sizeof(attr);
    attr.type = type;
    attr.config = config;
    attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
    return static_cast<int>(syscall(SYS_perf_event_open, &attr, -1, cpu, -1, PERF_FLAG_FD_CLOEXEC));
}

std::string_view token(int fd, const char* file, std::span<char> buffer) {
    const auto input = proc::readFile(fd, file, buffer);
    if (!input || input->clipped)
        return {};
    auto rest = input->text;
    const auto value = proc::field(rest);
    return proc::field(rest).empty() ? value : std::string_view{};
}
std::optional<unsigned> gauge(int fd, const char* file) {
    std::array<char, 32> buffer;
    return proc::number<unsigned>(token(fd, file, buffer));
}
std::optional<std::uint64_t> configuration(std::string_view text, bool engine) {
    const std::string_view key = engine ? "config=" : "event=";
    if (!text.starts_with(key))
        return {};
    text.remove_prefix(key.size());
    if (!text.starts_with("0x"))
        return proc::number<std::uint64_t>(text);
    text.remove_prefix(2);
    std::uint64_t config{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), config, 16);
    if (error != std::errc{} || end != text.data() + text.size())
        return {};
    return config;
}
} // namespace

void IntelGpu::Event::bind(const fs::path& pmu, const char* event, std::string_view unit, OpenEvent openEvent) {
    std::array<char, 128> buffer;
    const auto read = [&](const fs::path& file) { return token(AT_FDCWD, (pmu / file).c_str(), buffer); };
    const auto file = fs::path("events") / event;
    const auto id = proc::number<unsigned>(read("type"));
    // A package mask with several CPUs needs topology matching. Leave it unbound.
    const auto core = proc::number<int>(read("cpumask"));
    const bool engine = unit == "ns";
    const auto code = configuration(read(file), engine);
    if (!id || !core || *core < 0 || !code || read(file.string() + ".unit") != unit)
        return;
    if (engine)
        scale = 1e-9;
    else {
        const auto factor = proc::number<double>(read(file.string() + ".scale"));
        if (!factor || !std::isfinite(*factor) || *factor <= 0)
            return;
        scale = *factor * (unit == "MiB" ? 1048576. : 1.);
    }
    type = *id;
    config = *code;
    cpu = *core;
    fd = openEvent(type, config, cpu);
    if (fd < 0)
        scale = 0;
}
void IntelGpu::Event::closeEvent() {
    if (fd >= 0)
        close(std::exchange(fd, -1));
}
namespace {
float readRate(const IntelCount& prior, const IntelCount& now, double scale, bool busy) {
    if (now.value < prior.value || now.enabled <= prior.enabled || now.running <= prior.running)
        return GpuActivity::missing;
    const auto elapsed = now.enabled - prior.enabled;
    const auto delta = now.value - prior.value;
    if (now.running - prior.running != elapsed)
        return GpuActivity::missing;
    if (busy) {
        // i915 estimates busy time on a sampling timer. Allow one 2 ms sampling edge.
        if (delta > elapsed && delta - elapsed > 2000000)
            return GpuActivity::missing;
        return static_cast<float>(std::min(1., static_cast<double>(delta) / elapsed));
    }
    const auto rate = static_cast<float>(delta * scale * 1e9 / elapsed);
    return std::isfinite(rate) ? rate : GpuActivity::missing;
}

} // namespace

GpuActivity IntelRates::observe(const IntelSample& sample) {
    GpuActivity activity;
    const auto rate = [&](unsigned i, double scale = 1.) {
        if (!(sample.measured & previous_.measured & (1u << i)))
            return GpuActivity::missing;
        return readRate(previous_.counters[i], sample.counters[i], scale, i < activity.engines.size());
    };
    for (unsigned i = 0; i < activity.engines.size(); ++i)
        activity.engines[i] = rate(i);
    if (sample.bytesPerRequest == previous_.bytesPerRequest)
        activity.bytesPerSecond = rate(4, sample.bytesPerRequest);
    if (sample.joulesPerTick == previous_.joulesPerTick)
        activity.watts = rate(5, sample.joulesPerTick);
    if (sample.clockMHz != UINT32_MAX)
        activity.clockMHz = static_cast<float>(sample.clockMHz);
    if (sample.sleepMs != UINT64_MAX && sample.sleepMs >= previous_.sleepMs && sample.awakeNs > previous_.awakeNs) {
        const double elapsed = (sample.awakeNs - previous_.awakeNs) / 1e6;
        const double delta = sample.sleepMs - previous_.sleepMs;
        // Allow millisecond quantization, reject discontinuities during power transitions.
        if (delta <= elapsed + 1.)
            activity.sleep = static_cast<float>(std::min(1., delta / elapsed));
    }
    previous_ = sample;
    return activity;
}

IntelGpu::IntelGpu(int directory, OpenEvent openEvent) : directory_(directory), openEvent_(openEvent) {}
std::unique_ptr<IntelGpu> IntelGpu::discover(const fs::path& pci, GpuAdapter& adapter, const fs::path& events,
                                             OpenEvent openEvent) {
    std::error_code error;
    if (pci.filename() != "0000:00:02.0" || fs::read_symlink(pci / "driver", error).filename() != "i915")
        return {};
    for (fs::directory_iterator it(pci / "drm", error), end; !error && it != end; it.increment(error)) {
        const auto name = it->path().filename().string();
        if (!name.starts_with("card") || !proc::number<unsigned>(std::string_view(name).substr(4)))
            continue;
        const auto gt = it->path() / "gt";
        if (fs::exists(gt / "gt1", error) || error)
            continue;
        const int fd = open((gt / "gt0").c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY);
        if (fd < 0)
            continue;
        if (!openEvent)
            openEvent = openCounter;
        auto gpu = std::unique_ptr<IntelGpu>(new IntelGpu(fd, openEvent));
        auto& counters = gpu->counters_;
        constexpr std::array engines{"rcs0-busy", "bcs0-busy", "vcs0-busy", "vecs0-busy"};
        for (std::size_t i = 0; i < engines.size(); ++i)
            counters[i].bind(events / "i915", engines[i], "ns", openEvent);
        counters[4].bind(events / "uncore_imc", "gt_requests", "MiB", openEvent);
        counters[5].bind(events / "power", "energy-gpu", "Joules", openEvent);
        adapter.hasUtilization =
            std::ranges::any_of(std::span(counters).first(4), [](const auto& event) { return event.fd >= 0; });
        adapter.monitor = adapter.hasUtilization ? GpuMonitor::engines : GpuMonitor::clock;
        adapter.maxClockMHz = gauge(fd, "rps_RP0_freq_mhz").value_or(0);
        return gpu;
    }
    return {};
}
IntelGpu::~IntelGpu() {
    stop();
    close(directory_);
}
void IntelGpu::stop() {
    if (!std::exchange(running_, false))
        return;
    for (auto& event : counters_)
        event.closeEvent();
    rates_ = {};
}
IntelSample IntelGpu::sample(bool suspended) {
    if (!std::exchange(running_, true))
        for (auto& event : counters_)
            if (event.scale > 0)
                event.fd = openEvent_(event.type, event.config, event.cpu);
    IntelSample result;
    result.bytesPerRequest = counters_[4].scale;
    result.joulesPerTick = counters_[5].scale;
    const auto boot = clockTime<nanoseconds>(CLOCK_BOOTTIME);
    const auto awake = clockTime<nanoseconds>(CLOCK_MONOTONIC);
    for (unsigned i = 0; i < counters_.size(); ++i) {
        auto& value = result.counters[i];
        if (const int fd = counters_[i].fd; fd >= 0) {
            result.opened |= 1u << i;
            if (::read(fd, &value, sizeof(value)) == sizeof(value))
                result.measured |= 1u << i;
        }
    }
    // Reading the GT sysfs attributes can wake a runtime-suspended device.
    if (!suspended) {
        result.clockMHz = gauge(directory_, "rps_act_freq_mhz").value_or(UINT32_MAX);
        std::array<char, 32> buffer;
        result.sleepMs =
            proc::number<std::uint64_t>(token(directory_, "rc6_residency_ms", buffer)).value_or(UINT64_MAX);
    }
    result.awakeNs = (awake + (clockTime<nanoseconds>(CLOCK_MONOTONIC) - awake) / 2).count();
    result.bootNs = (boot + (clockTime<nanoseconds>(CLOCK_BOOTTIME) - boot) / 2).count();
    return result;
}
} // namespace procglass
