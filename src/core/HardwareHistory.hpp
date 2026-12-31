#pragma once
#include "core/IntervalRing.hpp"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace procglass {
// A missing metric leaves its own track uncovered. Zero is a valid observation.
inline constexpr double noReading = std::numeric_limits<double>::quiet_NaN();
enum class Resource { cpu, memory, disk, network, gpu, vram };
constexpr bool usesGpuAdapter(Resource resource) {
    return resource == Resource::gpu || resource == Resource::vram;
}
enum class Metric : unsigned {
    cpu,
    cores,
    cpuStall,
    usedRam,
    available,
    residentAnon,
    ramTotal,
    memoryStall,
    swapUsed,
    swapTotal,
    swapFraction,
    swapIn,
    swapOut,
    diskRead,
    diskWrite,
    ioStall,
    receive,
    transmit,
    lowMemory,
    outstandingIo,
    gpuBusy,
    gpuExecution,
    gpuBandwidth,
    vramUsed,
    vramTotal,
    cpuTemperature,
    gpuTemperature,
    diskTemperature,
    readyThreads,
    gpuRender,
    gpuCopy,
    gpuVideo,
    gpuEnhance,
    gpuClock,
    gpuSleep,
    gpuTraffic,
    gpuPower,
    gpuResident,
    count
};
constexpr bool isTemperature(Metric metric) {
    return metric >= Metric::cpuTemperature && metric <= Metric::diskTemperature;
}
struct HardwareValues {
    // Scalar measurements. GPU utilization has an adapter dimension and is packed separately.
    std::array<double, static_cast<unsigned>(Metric::gpuBusy)> values;
    HardwareValues() {
        values.fill(noReading);
    }
    double& operator[](Metric key) {
        assert(static_cast<unsigned>(key) < values.size());
        return values[static_cast<unsigned>(key)];
    }
    double operator[](Metric key) const {
        assert(static_cast<unsigned>(key) < values.size());
        return values[static_cast<unsigned>(key)];
    }
};
struct GpuPercentages {
    static constexpr std::size_t capacity = 16;
    static constexpr std::uint8_t missing = 255;
    std::array<std::uint8_t, capacity> percent;
    GpuPercentages() {
        percent.fill(missing);
    }
    [[nodiscard]] double fraction(std::size_t slot) const {
        return slot < capacity && percent[slot] <= 100 ? percent[slot] / 100. : noReading;
    }
};
struct HardwareInterval {
    Milliseconds begin{}, end{};
    HardwareValues measured;
    // Gauges hold the observed start value until the next sample. Keep the actual reading at the right boundary.
    double usedRamAtEnd{noReading};
    double availableAtEnd{noReading};
    double residentAtEnd{noReading};
    double swapUsedAtEnd{noReading}, swapTotalAtEnd{noReading};
    GpuPercentages gpu{};
    float lowMemoryAtEnd{static_cast<float>(noReading)}, outstandingAtEnd{static_cast<float>(noReading)};
    [[nodiscard]] double value(Metric metric, std::size_t gpuSlot = 0) const {
        return metric == Metric::gpuBusy ? gpu.fraction(gpuSlot) : measured[metric];
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t gpuSlot) const {
        switch (metric) {
        case Metric::lowMemory:
            return lowMemoryAtEnd;
        case Metric::outstandingIo:
            return outstandingAtEnd;
        case Metric::usedRam:
            return usedRamAtEnd;
        case Metric::available:
            return availableAtEnd;
        case Metric::swapTotal:
            return swapTotalAtEnd;
        case Metric::swapUsed:
            return swapUsedAtEnd;
        case Metric::residentAnon:
            return residentAtEnd;
        default:
            return value(metric, gpuSlot);
        }
    }
};

struct VramReading {
    static constexpr auto missing = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t used{missing}, total{missing};
    [[nodiscard]] double value(Metric metric) const {
        const auto bytes = metric == Metric::vramUsed ? used : total;
        return bytes == missing ? noReading : static_cast<double>(bytes);
    }
};
using VramReadings = std::array<VramReading, GpuPercentages::capacity>;
struct VramInterval {
    Milliseconds begin, end;
    VramReading first, last;
    [[nodiscard]] double value(Metric metric, std::size_t) const {
        return first.value(metric);
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t) const {
        return last.value(metric);
    }
};

constexpr bool isEngineMetric(Metric metric) {
    return metric >= Metric::gpuRender && metric <= Metric::gpuPower;
}
// Engine fractions, deep sleep, bytes/s and W cover the interval ending at this read.
// Only the clock is a point observation.
struct GpuActivity {
    static constexpr float missing = std::numeric_limits<float>::quiet_NaN();
    std::array<float, 4> engines{missing, missing, missing, missing};
    float clockMHz{missing}, sleep{missing}, bytesPerSecond{missing}, watts{missing};
    [[nodiscard]] double value(Metric metric) const {
        switch (metric) {
        case Metric::gpuBusy:
            return std::fmax(std::fmax(engines[0], engines[1]), std::fmax(engines[2], engines[3]));
        case Metric::gpuRender:
            return engines[0];
        case Metric::gpuCopy:
            return engines[1];
        case Metric::gpuVideo:
            return engines[2];
        case Metric::gpuEnhance:
            return engines[3];
        case Metric::gpuClock:
            return clockMHz;
        case Metric::gpuSleep:
            return sleep;
        case Metric::gpuTraffic:
            return bytesPerSecond;
        case Metric::gpuPower:
            return watts;
        default:
            return noReading;
        }
    }
};
struct GpuActivityInterval {
    Milliseconds begin, end;
    GpuActivity activity;
    float clockAtEnd;
    [[nodiscard]] double value(Metric metric, std::size_t) const {
        return activity.value(metric);
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t slot) const {
        return metric == Metric::gpuClock ? clockAtEnd : value(metric, slot);
    }
};
enum class GpuMonitor { standard, engines, clock };
struct GpuAdapter {
    std::string label; // Includes the PCI address to distinguish identical models.
    bool hasUtilization{};
    std::string id{};
    GpuMonitor monitor{};
    unsigned maxClockMHz{};
    bool operator==(const GpuAdapter&) const = default;
};
enum class DeviceKind { disk, partition, virtualDisk, interface, virtualInterface };
struct IoDevice {
    std::string name, id;
    DeviceKind kind{};
    bool operator==(const IoDevice&) const = default;
};
struct DeviceNames {
    static constexpr std::size_t maxIoDevices = 32;
    std::string disk;
    std::string network;
    std::vector<GpuAdapter> gpus{};
    std::vector<IoDevice> disks{}, interfaces{};
    bool operator==(const DeviceNames&) const = default;
};

inline constexpr std::size_t primaryIoDevice = DeviceNames::maxIoDevices;
struct Temperatures {
    float cpu{static_cast<float>(noReading)};
    std::array<float, GpuPercentages::capacity> gpus;
    std::array<float, DeviceNames::maxIoDevices> disks;
    Temperatures() {
        gpus.fill(noReading);
        disks.fill(noReading);
    }
};
struct GaugeInterval {
    Milliseconds begin, end;
    float first, last;
    double value(Metric, std::size_t) const {
        return first;
    }
    double endValue(Metric, std::size_t) const {
        return last;
    }
};
struct GaugeReading {
    Milliseconds time{}, until{};
    float value{static_cast<float>(noReading)};
};
struct GaugeTiming {
    Milliseconds time, until;
    bool continuous;
};
constexpr bool isGpuCounter(Metric metric) {
    return metric == Metric::gpuExecution || metric == Metric::gpuBandwidth;
}
struct GpuCounterInterval {
    Milliseconds begin, end;
    double execution, bandwidth;
    [[nodiscard]] double value(Metric metric, std::size_t) const {
        return metric == Metric::gpuExecution ? execution : bandwidth;
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t slot) const {
        return value(metric, slot);
    }
};
struct IoInterval {
    Milliseconds begin, end;
    double input, output;
    float outstanding{static_cast<float>(noReading)}, outstandingAtEnd{static_cast<float>(noReading)};
    [[nodiscard]] double value(Metric metric, std::size_t) const {
        if (metric == Metric::outstandingIo)
            return outstanding;
        return metric == Metric::diskRead || metric == Metric::receive ? input : output;
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t slot) const {
        return metric == Metric::outstandingIo ? outstandingAtEnd : value(metric, slot);
    }
};
class HardwareHistory : public IntervalRing<HardwareInterval> {
  public:
    explicit HardwareHistory(std::size_t capacity) : IntervalRing(capacity), capacity_(capacity) {}
    [[nodiscard]] bool append(const HardwareInterval& interval) {
        if (!IntervalRing::append(interval))
            return false;
        if (std::isfinite(interval.measured[Metric::swapFraction]))
            lastSwapEnd_ = interval.end;
        return true;
    }
    [[nodiscard]] bool hasSwap() const {
        const auto parts = intervals();
        return !parts.front().empty() && parts.front().front().begin < lastSwapEnd_;
    }
    void clear() {
        IntervalRing::clear();
        lastSwapEnd_ = {};
    }
    void observeActivity(std::size_t slot, Milliseconds begin, Milliseconds end, const GpuActivity& first,
                         GpuActivity last) {
        if (slot >= activity_.size())
            return;
        auto& ring = activity_[slot];
        if (!ring)
            ring.emplace(capacity_);
        const bool paired = std::isfinite(first.clockMHz) && std::isfinite(last.clockMHz);
        const float clock = paired ? last.clockMHz : GpuActivity::missing;
        last.clockMHz = paired ? first.clockMHz : GpuActivity::missing;
        (void)ring->append({begin, end, last, clock});
    }
    [[nodiscard]] bool hasActivity(std::size_t slot) const {
        return slot < activity_.size() && activity_[slot].has_value();
    }
    [[nodiscard]] const GpuActivityInterval* activityAt(std::size_t slot, Milliseconds time) const {
        return hasActivity(slot) ? activity_[slot]->at(time) : nullptr;
    }
    // A helper reply may arrive after the coincident local hardware publication.
    // Only the live readout may hold the latest interval for one more period.
    void setTimedActivity(std::size_t slot) {
        timedActivity_ = slot;
    }
    [[nodiscard]] std::size_t timedActivity() const {
        return timedActivity_;
    }
    [[nodiscard]] const GpuActivityInterval* latestActivity(std::size_t slot) const {
        if (!hasActivity(slot))
            return nullptr;
        const auto parts = activity_[slot]->intervals();
        const auto tail = parts[1].empty() ? parts[0] : parts[1];
        return tail.empty() ? nullptr : &tail.back();
    }
    [[nodiscard]] const GpuActivityInterval* liveActivity(std::size_t slot, Milliseconds time) const {
        if (slot == timedActivity_) {
            const auto* last = latestActivity(slot);
            if (last && time >= last->end && time - last->end < last->end - last->begin)
                return last;
        }
        return activityAt(slot, time);
    }
    // A buffered driver can supply several completed busy windows at once.
    // Once selected, gaps in that stream cannot fall back to a polled gauge.
    void observeBusy(std::size_t slot, std::span<const GaugeInterval> readings) {
        if (slot >= busy_.size() || readings.empty())
            return;
        auto& ring = busy_[slot];
        if (!ring)
            ring.emplace(capacity_);
        for (const auto& reading : readings)
            if (reading.first >= 0 && reading.first <= 1 && reading.first == reading.last)
                (void)ring->append(reading);
    }
    [[nodiscard]] bool timedBusy(std::size_t slot) const {
        return slot < busy_.size() && busy_[slot].has_value();
    }
    [[nodiscard]] const GaugeInterval* latestBusy(std::size_t slot) const {
        if (!timedBusy(slot))
            return nullptr;
        const auto parts = busy_[slot]->intervals();
        const auto tail = parts[1].empty() ? parts[0] : parts[1];
        return tail.empty() ? nullptr : &tail.back();
    }
    [[nodiscard]] double liveBusy(std::size_t slot, Milliseconds time) const {
        const auto* last = latestBusy(slot);
        if (!last || time - last->end >= last->end - last->begin)
            return noReading;
        return time < last->begin ? valueAt(Metric::gpuBusy, time, slot) : last->first;
    }
    void observeVram(std::size_t slot, Milliseconds begin, Milliseconds end, VramReading first, VramReading last) {
        if (slot >= vram_.size())
            return;
        if (last.used == VramReading::missing)
            first.used = VramReading::missing;
        if (last.total == VramReading::missing)
            first.total = VramReading::missing;
        if (first.used == VramReading::missing && first.total == VramReading::missing)
            return;
        auto& ring = vram_[slot];
        if (!ring)
            ring.emplace(capacity_);
        (void)ring->append({begin, end, first, last});
    }
    // The validated profiler covers one physical adapter. Keep its independent
    // 100 ms intervals separate from the driver busy gauge across source changes.
    void observeGpuCounters(std::size_t slot, std::span<const GpuCounterInterval> intervals) {
        activeCounterSlot_ = slot;
        if (slot >= GpuPercentages::capacity || intervals.empty())
            return;
        if (counterSlot_ != slot) {
            counterSlot_ = slot;
            counters_.emplace(capacity_);
        }
        for (const auto& interval : intervals)
            (void)counters_->append(interval);
    }
    [[nodiscard]] std::size_t activeCounterSlot() const {
        return activeCounterSlot_;
    }
    [[nodiscard]] bool usingGpuCounters(std::size_t slot) const {
        return slot < GpuPercentages::capacity && slot == activeCounterSlot_;
    }
    [[nodiscard]] double liveCounter(Metric metric, std::size_t slot, Milliseconds time) const {
        if (!usingGpuCounters(slot) || slot != counterSlot_ || !counters_)
            return noReading;
        // The last complete 100 ms interval can trail the desktop clock by one trigger.
        const auto parts = counters_->intervals();
        const auto part = parts[1].empty() ? parts[0] : parts[1];
        if (part.empty() || time - part.back().end >= Milliseconds{100})
            return noReading;
        if (time < part.back().begin)
            return valueAt(metric, time, slot);
        return part.back().value(metric, slot);
    }
    void publishTrayTo(HardwareHistory& destination) const {
        // The tray only reads aggregate hardware series. Keep stack and thermal history out of this publication.
        static_cast<IntervalRing&>(destination) = *this;
        destination.lastSwapEnd_ = lastSwapEnd_;
        destination.setPrimaryIoDevices(diskSlot_, networkSlot_);
        destination.io_ = io_;
        destination.busy_ = busy_;
        destination.activity_ = activity_;
        destination.timedActivity_ = timedActivity_;
        destination.vram_ = vram_;
        destination.resident_ = resident_;
        destination.counterSlot_ = counterSlot_;
        destination.activeCounterSlot_ = activeCounterSlot_;
        destination.counters_ = counters_;
    }
    void setPrimaryIoDevices(unsigned disk, unsigned network) {
        diskSlot_ = disk;
        networkSlot_ = network;
    }
    void observeGpuResident(std::size_t slot, float bytes, GaugeTiming timing) {
        if (slot < resident_.size())
            appendGauge(resident_[slot], bytes, timing, 151);
    }
    void invalidateGpuResident(std::size_t slot) {
        if (slot < resident_.size())
            resident_[slot].latest = {};
    }
    [[nodiscard]] GaugeReading latestGpuResident(std::size_t slot) const {
        return slot < resident_.size() ? resident_[slot].latest : GaugeReading{};
    }
    void observeTemperatures(const Temperatures& readings, GaugeTiming fast, std::optional<GaugeTiming> disk) {
        appendGauge(temperatures_[0], readings.cpu, fast, capacity_);
        for (std::size_t i = 0; i < readings.gpus.size(); ++i)
            appendGauge(temperatures_[1 + i], readings.gpus[i], fast, capacity_);
        if (disk)
            for (std::size_t i = 0; i < readings.disks.size(); ++i)
                observeDiskTemperature(i, readings.disks[i], *disk);
    }
    void observeDiskTemperature(std::size_t slot, float value, GaugeTiming timing) {
        if (slot < DeviceNames::maxIoDevices)
            appendGauge(temperatures_[1 + GpuPercentages::capacity + slot], value, timing, 301);
    }
    void invalidateTemperature(Metric metric, std::size_t slot) {
        if (const auto index = temperatureSlot(metric, slot, slot))
            temperatures_[*index].latest = {};
    }
    [[nodiscard]] GaugeReading latestTemperatureReading(Metric metric, std::size_t slot,
                                                        std::size_t ioSlot = primaryIoDevice) const {
        const auto index = temperatureSlot(metric, slot, ioSlot);
        return index ? temperatures_[*index].latest : GaugeReading{};
    }
    [[nodiscard]] double latestTemperature(Metric metric, std::size_t slot,
                                           std::size_t ioSlot = primaryIoDevice) const {
        return latestTemperatureReading(metric, slot, ioSlot).value;
    }
    void appendReadyThreads(const GaugeInterval& interval) {
        if (!ready_)
            ready_.emplace(601); // Five minutes at the fastest supported 500 ms period, plus a boundary.
        (void)ready_->append(interval);
    }
    void appendIo(Resource resource, std::size_t slot, const IoInterval& interval) {
        const bool disk = resource == Resource::disk;
        if (slot >= DeviceNames::maxIoDevices || slot == (disk ? diskSlot_ : networkSlot_))
            return;
        auto& ring = io_[(disk ? 0 : DeviceNames::maxIoDevices) + slot];
        if (!ring)
            ring.emplace(capacity_);
        (void)ring->append(interval);
    }
    void ensureCapacity(std::size_t capacity) {
        IntervalRing::ensureCapacity(capacity);
        capacity_ = std::max(capacity_, capacity);
        visitDeviceRings([&](auto& ring) { ring.ensureCapacity(capacity); });
    }
    void discardBefore(Milliseconds cutoff) {
        IntervalRing::discardBefore(cutoff);
        visitDeviceRings([&](auto& ring) { ring.discardBefore(cutoff); });
        if (ready_)
            ready_->discardBefore(cutoff);
        for (auto& track : resident_)
            if (track.history)
                track.history->discardBefore(cutoff);
        for (auto& track : temperatures_)
            if (track.history)
                track.history->discardBefore(cutoff);
    }
    // Query only the selected source. An adapter with no observations owns no ring storage.
    template <class Visit>
    void forMetric(Metric metric, std::size_t slot, Visit visit, std::size_t ioSlot = primaryIoDevice) const {
        if (metric == Metric::readyThreads) {
            if (ready_)
                visit(*ready_);
            return;
        }
        if (isTemperature(metric)) {
            if (const auto index = temperatureSlot(metric, slot, ioSlot))
                if (const auto& ring = temperatures_[*index].history)
                    visit(*ring);
            return;
        }
        if (isEngineMetric(metric) || (metric == Metric::gpuBusy && hasActivity(slot))) {
            if (hasActivity(slot))
                visit(*activity_[slot]);
            return;
        }
        if (metric == Metric::gpuBusy && timedBusy(slot)) {
            visit(*busy_[slot]);
            return;
        }
        if (isGpuCounter(metric)) {
            if (slot == counterSlot_ && counters_)
                visit(*counters_);
            return;
        }
        if (metric == Metric::gpuResident) {
            if (slot < resident_.size() && resident_[slot].history)
                visit(*resident_[slot].history);
            return;
        }
        if (metric == Metric::vramUsed || metric == Metric::vramTotal) {
            if (slot < vram_.size() && vram_[slot])
                visit(*vram_[slot]);
            return;
        }
        const bool disk = metric == Metric::diskRead || metric == Metric::diskWrite || metric == Metric::outstandingIo;
        const bool network = metric == Metric::receive || metric == Metric::transmit;
        if ((disk || network) && ioSlot != primaryIoDevice) {
            if (ioSlot >= DeviceNames::maxIoDevices)
                return;
            if (ioSlot != (disk ? diskSlot_ : networkSlot_)) {
                const auto& ring = io_[(disk ? 0 : DeviceNames::maxIoDevices) + ioSlot];
                if (ring)
                    visit(*ring);
                return;
            }
        }
        visit(static_cast<const IntervalRing<HardwareInterval>&>(*this));
    }
    [[nodiscard]] double valueAt(Metric metric, Milliseconds time, std::size_t slot,
                                 std::size_t ioSlot = primaryIoDevice) const {
        double value = noReading;
        forMetric(
            metric, slot,
            [&](const auto& ring) {
                if (const auto* sample = ring.at(time))
                    value = sample->value(metric, slot);
            },
            ioSlot);
        return value;
    }

  private:
    [[nodiscard]] std::optional<std::size_t> temperatureSlot(Metric metric, std::size_t slot,
                                                             std::size_t ioSlot) const {
        if (metric == Metric::cpuTemperature)
            return 0;
        if (metric == Metric::gpuTemperature && slot < GpuPercentages::capacity)
            return 1 + slot;
        slot = ioSlot == primaryIoDevice ? diskSlot_ : ioSlot;
        if (metric == Metric::diskTemperature && slot < DeviceNames::maxIoDevices)
            return 1 + GpuPercentages::capacity + slot;
        return std::nullopt;
    }
    struct GaugeTrack {
        std::optional<IntervalRing<GaugeInterval>> history;
        GaugeReading latest;
    };
    static void appendGauge(GaugeTrack& track, float value, GaugeTiming timing, std::size_t capacity) {
        if (!std::isfinite(value) && !std::isfinite(track.latest.value))
            return;
        const auto prior = std::exchange(track.latest, GaugeReading{timing.time, timing.until, value});
        if (!std::isfinite(prior.value) || timing.time <= prior.time ||
            timing.time - prior.time >= std::chrono::minutes(5))
            return;
        const bool pair = timing.continuous && std::isfinite(value);
        if (!track.history)
            track.history.emplace(capacity);
        // Keep the leading observation when a completed interval would cross a gap.
        (void)track.history->append(
            {prior.time, pair ? timing.time : prior.time + Milliseconds{1}, prior.value, pair ? value : prior.value});
    }
    template <class Visit> void visitDeviceRings(Visit visit) {
        if (counters_)
            visit(*counters_);
        for (auto& ring : activity_)
            if (ring)
                visit(*ring);
        for (auto& ring : busy_)
            if (ring)
                visit(*ring);
        for (auto& ring : vram_)
            if (ring)
                visit(*ring);
        for (auto& ring : io_)
            if (ring)
                visit(*ring);
    }
    std::size_t diskSlot_{primaryIoDevice}, networkSlot_{primaryIoDevice};
    std::array<std::optional<IntervalRing<IoInterval>>, DeviceNames::maxIoDevices * 2> io_;
    std::size_t timedActivity_{GpuPercentages::capacity};
    std::size_t counterSlot_{GpuPercentages::capacity}, activeCounterSlot_{GpuPercentages::capacity};
    std::optional<IntervalRing<GpuCounterInterval>> counters_;
    Milliseconds lastSwapEnd_{};
    std::size_t capacity_;
    std::array<std::optional<IntervalRing<GpuActivityInterval>>, GpuPercentages::capacity> activity_;
    std::array<std::optional<IntervalRing<GaugeInterval>>, GpuPercentages::capacity> busy_;
    std::array<std::optional<IntervalRing<VramInterval>>, GpuPercentages::capacity> vram_;
    std::optional<IntervalRing<GaugeInterval>> ready_;
    std::array<GaugeTrack, GpuPercentages::capacity> resident_;
    std::array<GaugeTrack, 1 + GpuPercentages::capacity + DeviceNames::maxIoDevices> temperatures_;
};

} // namespace procglass
