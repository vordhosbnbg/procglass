#include "collect/CpuCapture.hpp"
#include <cmath>

namespace procglass {
using namespace std::chrono_literals;
namespace {
void retainTemperatures(Temperatures& readings, const TrackingSources& sources) {
    if (!sources.cpuDetails)
        readings.cpu = noReading;
    for (std::size_t i = 0; i < readings.gpus.size(); ++i)
        if (!sources.gpuBusy[i])
            readings.gpus[i] = noReading;
    for (std::size_t i = 0; i < readings.disks.size(); ++i)
        if (!sources.disks[i])
            readings.disks[i] = noReading;
}
} // namespace
CpuCapture::CpuCapture(DeviceNames devices, long ticksPerSecond) : ticksPerSecond_(ticksPerSecond) {
    const auto defaults = resolveGraphs({}, devices);
    for (const auto& row : std::span(defaults.rows).first(defaults.count)) {
        if (row.resource == Resource::disk)
            defaultDisk_ = row.slot;
        if (row.resource == Resource::network)
            defaultInterface_ = row.slot;
    }
    snapshot_.hardware.setPrimaryIoDevices(defaultDisk_, defaultInterface_);
    snapshot_.devices = std::move(devices);
}

void CpuSnapshot::publishTo(CpuSnapshot& destination, bool includeHardware, bool includeTrayHardware) const {
    destination.end = end;
    destination.workloadPending = workloadPending;
    destination.history = history;
    if (includeHardware) {
        destination.hardware = hardware;
        destination.devices = devices;
        destination.stacks.syncFrom(stacks);
    } else if (includeTrayHardware) {
        const auto slot = hardware.timedActivity();
        if (destination.hardware.timedActivity() != slot ||
            (slot < devices.gpus.size() && (slot >= destination.devices.gpus.size() ||
                                            devices.gpus[slot].monitor != destination.devices.gpus[slot].monitor)))
            destination.devices = devices;
        hardware.publishTrayTo(destination.hardware);
    }
}

void CpuCapture::setTimedGpuActivity(std::size_t slot, std::optional<GpuMonitor> monitor) {
    if (slot >= snapshot_.devices.gpus.size() || slot >= GpuPercentages::capacity)
        return;
    auto& adapter = snapshot_.devices.gpus[slot];
    previousHardware_.activity[slot].reset();
    adapter.hasUtilization = monitor == GpuMonitor::engines;
    adapter.monitor = monitor.value_or(GpuMonitor::clock);
    snapshot_.hardware.setTimedActivity(monitor ? slot : GpuPercentages::capacity);
}

void CpuCapture::appendStack(Milliseconds end, std::span<const std::optional<CpuCounters>> logical) {
    if (logical.empty() || logical.size() != previousLogical_.size())
        return;
    units_.resize(logical.size());
    for (std::size_t id = 0; id < logical.size(); ++id) {
        const auto& before = previousLogical_[id];
        const auto& after = logical[id];
        // A topology change inside this interval makes its capacity unknown.
        if (before.has_value() != after.has_value())
            return;
        if (!after) {
            units_[id] = CpuStackHistory::offline;
            continue;
        }
        const auto busy = cpuBusyFraction(*before, *after);
        if (!busy)
            return;
        units_[id] = static_cast<std::uint8_t>(std::lround(*busy * CpuStackHistory::full));
    }
    (void)snapshot_.stacks.append(snapshot_.end, end, units_);
}

void CpuCapture::retainSources(const TrackingSources& sources, HardwareReading* inFlight) {
    previousHardware_.retainSources(sources, defaultDisk_, defaultInterface_);
    if (!sources.cpuDetails)
        snapshot_.hardware.invalidateTemperature(Metric::cpuTemperature, 0);
    for (std::size_t slot = 0; slot < sources.gpuBusy.size(); ++slot)
        if (!sources.gpuBusy[slot])
            snapshot_.hardware.invalidateTemperature(Metric::gpuTemperature, slot);
    for (std::size_t slot = 0; slot < sources.vram.size(); ++slot)
        if (!sources.vram[slot])
            snapshot_.hardware.invalidateGpuResident(slot);
    for (std::size_t slot = 0; slot < sources.disks.size(); ++slot)
        if (!sources.disks[slot])
            snapshot_.hardware.invalidateTemperature(Metric::diskTemperature, slot);
    if (!sources.cpuDetails) {
        previousLogical_.clear();
        lastReady_.reset();
    }
    if (inFlight)
        inFlight->retainSources(sources, defaultDisk_, defaultInterface_);
}
GaugeTiming CpuCapture::GaugeClock::advance(Milliseconds boot, Milliseconds awake, Milliseconds period) {
    const auto elapsed = boot - lastBoot;
    const bool continuous = lastBoot >= 0ms && elapsed > 0ms && elapsed <= 2 * std::max(period, lastPeriod) &&
                            std::abs((elapsed - (awake - lastAwake)).count()) <= 2;
    lastBoot = boot;
    lastAwake = awake;
    lastPeriod = period;
    return {boot, boot + 2 * period, continuous};
}
void CpuCapture::observeReadyThreads(Milliseconds boot, Milliseconds awake, std::optional<unsigned> ready,
                                     Milliseconds period) {
    const auto prior = readyClock_.lastBoot;
    const auto timing = readyClock_.advance(boot, awake, period);
    if (timing.continuous && lastReady_ && ready)
        snapshot_.hardware.appendReadyThreads(
            {prior, boot, static_cast<float>(*lastReady_), static_cast<float>(*ready)});
    lastReady_ = ready;
}
void CpuCapture::observeTemperatures(Milliseconds boot, Milliseconds awake, Temperatures readings,
                                     const TrackingSources& sources, Milliseconds period, bool disksDue) {
    retainTemperatures(readings, sources);
    snapshot_.hardware.observeTemperatures(readings, fastThermals_.advance(boot, awake, period), {});
    if (disksDue)
        for (std::size_t i = 0; i < readings.disks.size(); ++i)
            observeDiskTemperature(i, boot, awake, readings.disks[i], period);
}
void CpuCapture::observeDiskTemperature(std::size_t slot, Milliseconds boot, Milliseconds awake, float value,
                                        Milliseconds period) {
    if (slot < diskThermals_.size())
        snapshot_.hardware.observeDiskTemperature(slot, value,
                                                  diskThermals_[slot].advance(boot, awake, std::max(period, 1000ms)));
}
void CpuCapture::observe(Milliseconds bootTime, Milliseconds awakeTime, std::optional<CpuCounters> counters,
                         const HardwareReading& hardware, SamplingInterval interval,
                         std::span<const std::optional<CpuCounters>> logical) {
    if (logical.size() > CpuStackHistory::maxWidth)
        logical = {};
    const auto elapsed = bootTime - snapshot_.end;
    const auto awake = awakeTime - lastAwake_;
    if (elapsed < 0ms || awake < 0ms)
        return;
    if (interval != previousInterval_) {
        const auto capacity = 1 + CpuSnapshot::retention / interval.duration();
        snapshot_.hardware.ensureCapacity(capacity);
        snapshot_.history.ensureCapacity(capacity);
    }
    const auto expected = std::max(interval.duration(), previousInterval_.duration());
    previousInterval_ = interval;
    if (elapsed > 0ms && elapsed <= 2 * expected && std::abs((elapsed - awake).count()) <= 2) {
        auto interval = hardwareInterval(snapshot_.end, bootTime, previousHardware_, hardware);
        if (previous_ && counters) {
            if (auto busy = cpuBusyFraction(*previous_, *counters)) {
                const auto busyTicks = counters->busyTicks - previous_->busyTicks;
                const double idleTicks = counters->idleTicks - previous_->idleTicks;
                const double capacity = ticksPerSecond_ > 0 ? (static_cast<double>(busyTicks) + idleTicks) * 1000. /
                                                                  ticksPerSecond_ / elapsed.count()
                                                            : 0.;
                (void)snapshot_.history.append({snapshot_.end, bootTime, *busy, capacity});
                interval.measured[Metric::cpu] = *busy;
                appendStack(bootTime, logical);
                if (ticksPerSecond_ > 0 && counters->stealTicks >= previous_->stealTicks) {
                    const auto stolen = counters->stealTicks - previous_->stealTicks;
                    if (busyTicks >= stolen)
                        interval.measured[Metric::cores] =
                            static_cast<double>(busyTicks - stolen) / ticksPerSecond_ * 1000.0 / elapsed.count();
                }
            }
        }
        (void)snapshot_.hardware.append(interval);
        const auto appendRates = [&](Resource resource, const auto& before, const auto& after, unsigned primary,
                                     std::size_t count) {
            for (std::size_t i = 0; i < std::min(count, after.size()); ++i) {
                if (i == primary || !before[i] || !after[i])
                    continue;
                if (const auto rate = transferRates(*before[i], *after[i], elapsed))
                    snapshot_.hardware.appendIo(resource, i,
                                                {snapshot_.end, bootTime, rate->readBytesPerSecond,
                                                 rate->writtenBytesPerSecond, rate->outstanding,
                                                 rate->outstandingAtEnd});
            }
        };
        appendRates(Resource::disk, previousHardware_.disks, hardware.disks, defaultDisk_,
                    snapshot_.devices.disks.size());
        appendRates(Resource::network, previousHardware_.interfaces, hardware.interfaces, defaultInterface_,
                    snapshot_.devices.interfaces.size());
        const auto count = std::min(snapshot_.devices.gpus.size(), hardware.vram.size());
        for (std::size_t i = 0; i < count; ++i) {
            snapshot_.hardware.observeVram(i, snapshot_.end, bootTime, previousHardware_.vram[i], hardware.vram[i]);
            if (previousHardware_.activity[i] && hardware.activity[i])
                snapshot_.hardware.observeActivity(i, snapshot_.end, bootTime, *previousHardware_.activity[i],
                                                   *hardware.activity[i]);
        }
    }
    previousLogical_.assign(logical.begin(), logical.end());
    snapshot_.stacks.discardBefore(bootTime - CpuSnapshot::retention);
    previousHardware_ = hardware;
    snapshot_.hardware.discardBefore(bootTime - CpuSnapshot::retention);
    snapshot_.end = bootTime;
    snapshot_.history.discardBefore(bootTime - CpuSnapshot::retention);
    lastAwake_ = awakeTime;
    previous_ = counters;
}

} // namespace procglass
