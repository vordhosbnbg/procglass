#pragma once
#include "collect/CounterValues.hpp"
#include "core/CpuHistory.hpp"
#include "core/CpuStackHistory.hpp"
#include "core/SamplingInterval.hpp"

namespace procglass {
struct CpuSnapshot {
    static constexpr Milliseconds retention = std::chrono::minutes(5);
    CpuHistory history{1 + retention / SamplingInterval{}.duration()};
    HardwareHistory hardware{1 + retention / SamplingInterval{}.duration()};
    CpuStackHistory stacks;
    DeviceNames devices;
    Milliseconds end{};
    // At publication time an active workload source still owed a reply.
    bool workloadPending{};
    void publishTo(CpuSnapshot& destination, bool includeHardware, bool includeTrayHardware = false) const;
};

// All times are elapsed since capture start. Boot time includes suspend; awake time excludes it.
class CpuCapture {
  public:
    explicit CpuCapture(DeviceNames devices = {}, long ticksPerSecond = 0);
    void retainSources(const TrackingSources& sources, HardwareReading* inFlight = nullptr);
    void observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters,
                 const HardwareReading& hardware = {}, SamplingInterval interval = {},
                 std::span<const std::optional<CpuCounters>> logical = {});
    void observeReadyThreads(Milliseconds boot, Milliseconds awake, std::optional<unsigned> ready, Milliseconds period);
    void observeTemperatures(Milliseconds boot, Milliseconds awake, Temperatures readings,
                             const TrackingSources& sources, Milliseconds period, bool disksDue = true);
    void observeGpuResident(std::size_t slot, Milliseconds boot, Milliseconds awake, float bytes, Milliseconds period) {
        if (slot < gpuMemory_.size())
            snapshot_.hardware.observeGpuResident(slot, bytes, gpuMemory_[slot].advance(boot, awake, period));
    }
    void observeDiskTemperature(std::size_t slot, Milliseconds boot, Milliseconds awake, float value,
                                Milliseconds period);
    // A timestamped GPU source takes over the local gauge until it disconnects.
    void setTimedGpuActivity(std::size_t slot, std::optional<GpuMonitor> monitor);
    void observeGpuActivity(std::size_t slot, Milliseconds begin, Milliseconds end, const GpuActivity& first,
                            const GpuActivity& last) {
        snapshot_.hardware.observeActivity(slot, begin, end, first, last);
    }
    void observeGpuCounters(std::size_t slot, std::span<const GpuCounterInterval> intervals) {
        snapshot_.hardware.observeGpuCounters(slot, intervals);
    }
    void observeBusy(std::size_t slot, std::span<const GaugeInterval> intervals) {
        snapshot_.hardware.observeBusy(slot, intervals);
    }
    [[nodiscard]] const CpuSnapshot& snapshot() const {
        return snapshot_;
    }

  private:
    void appendStack(Milliseconds end, std::span<const std::optional<CpuCounters>> logical);
    LogicalCpuCounters previousLogical_;
    std::vector<std::uint8_t> units_;
    CpuSnapshot snapshot_;
    unsigned defaultDisk_{missingDevice}, defaultInterface_{missingDevice};
    long ticksPerSecond_;
    HardwareReading previousHardware_;
    struct GaugeClock {
        Milliseconds lastBoot{-1}, lastAwake{}, lastPeriod{};
        GaugeTiming advance(Milliseconds boot, Milliseconds awake, Milliseconds period);
    } fastThermals_, readyClock_;
    std::array<GaugeClock, GpuPercentages::capacity> gpuMemory_;
    std::array<GaugeClock, DeviceNames::maxIoDevices> diskThermals_;
    std::optional<unsigned> lastReady_;
    SamplingInterval previousInterval_;
    Milliseconds lastAwake_{};
    std::optional<CpuCounters> previous_;
};

} // namespace procglass
