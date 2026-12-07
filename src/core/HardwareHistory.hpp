#pragma once
#include "core/IntervalRing.hpp"
#include <cassert>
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
    diskRead,
    diskWrite,
    ioStall,
    receive,
    transmit,
    gpuBusy,
    vramUsed,
    vramTotal,
    count
};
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
    GpuPercentages gpu{};
    [[nodiscard]] double value(Metric metric, std::size_t gpuSlot = 0) const {
        return metric == Metric::gpuBusy ? gpu.fraction(gpuSlot) : measured[metric];
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t gpuSlot) const {
        switch (metric) {
        case Metric::usedRam:
            return usedRamAtEnd;
        case Metric::available:
            return availableAtEnd;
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

struct GpuAdapter {
    std::string label; // Includes the PCI address to distinguish identical models.
    bool hasUtilization{};
    std::string id{};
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
struct IoInterval {
    Milliseconds begin, end;
    double input, output;
    [[nodiscard]] double value(Metric metric, std::size_t) const {
        return metric == Metric::diskRead || metric == Metric::receive ? input : output;
    }
    [[nodiscard]] double endValue(Metric metric, std::size_t slot) const {
        return value(metric, slot);
    }
};
class HardwareHistory : public IntervalRing<HardwareInterval> {
  public:
    explicit HardwareHistory(std::size_t capacity) : IntervalRing(capacity), capacity_(capacity) {}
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
    void setPrimaryIoDevices(unsigned disk, unsigned network) {
        diskSlot_ = disk;
        networkSlot_ = network;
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
    }
    // Query only the selected source. An adapter with no observations owns no ring storage.
    template <class Visit>
    void forMetric(Metric metric, std::size_t slot, Visit visit, std::size_t ioSlot = primaryIoDevice) const {
        if (metric == Metric::vramUsed || metric == Metric::vramTotal) {
            if (slot < vram_.size() && vram_[slot])
                visit(*vram_[slot]);
            return;
        }
        const bool disk = metric == Metric::diskRead || metric == Metric::diskWrite;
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
    template <class Visit> void visitDeviceRings(Visit visit) {
        for (auto& ring : vram_)
            if (ring)
                visit(*ring);
        for (auto& ring : io_)
            if (ring)
                visit(*ring);
    }
    std::size_t diskSlot_{primaryIoDevice}, networkSlot_{primaryIoDevice};
    std::array<std::optional<IntervalRing<IoInterval>>, DeviceNames::maxIoDevices * 2> io_;
    std::size_t capacity_;
    std::array<std::optional<IntervalRing<VramInterval>>, GpuPercentages::capacity> vram_;
};

} // namespace procglass
