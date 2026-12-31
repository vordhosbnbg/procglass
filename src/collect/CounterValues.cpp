#include "collect/CounterValues.hpp"

namespace procglass {
std::optional<double> cpuBusyFraction(CpuCounters before, CpuCounters after) {
    if (after.busyTicks < before.busyTicks || after.idleTicks < before.idleTicks) {
        return std::nullopt;
    }
    const auto busy = static_cast<double>(after.busyTicks - before.busyTicks);
    const auto idle = static_cast<double>(after.idleTicks - before.idleTicks);
    if (busy + idle == 0) {
        return std::nullopt;
    }
    return busy / (busy + idle);
}

std::optional<TransferRates> transferRates(DeviceCounters before, DeviceCounters after,
                                           std::chrono::milliseconds elapsed) {
    if (elapsed.count() <= 0 || before.identity != after.identity || before.generation != after.generation ||
        after.read < before.read || after.written < before.written)
        return {};
    const double scale = 1000.0 / elapsed.count();
    TransferRates rates{(after.read - before.read) * scale, (after.written - before.written) * scale};
    if (before.outstanding && after.outstanding) {
        rates.outstanding = static_cast<float>(*before.outstanding);
        rates.outstandingAtEnd = static_cast<float>(*after.outstanding);
    }
    return rates;
}

std::optional<double> stallFraction(std::uint64_t before, std::uint64_t after, std::chrono::milliseconds elapsed) {
    if (after < before || elapsed.count() <= 0)
        return {};
    const auto micros = after - before;
    const auto durationMicros = 1000.0 * elapsed.count();
    if (micros > durationMicros + 2000.0)
        return {};
    const double fraction = micros / durationMicros;
    // Clock and kernel accounting boundaries can differ slightly at the sample edge.
    return std::min(fraction, 1.0);
}
void HardwareReading::retainSources(const TrackingSources& sources, unsigned primaryDisk, unsigned primaryInterface) {
    for (std::size_t i = 0; i < disks.size(); ++i) {
        if (!sources.disks[i])
            disks[i].reset();
        if (!sources.interfaces[i])
            interfaces[i].reset();
    }
    if (primaryDisk >= disks.size() || !sources.disks[primaryDisk])
        disk.reset();
    if (primaryInterface >= interfaces.size() || !sources.interfaces[primaryInterface])
        network.reset();
    for (std::size_t i = 0; i < vram.size(); ++i) {
        if (!sources.gpuBusy[i]) {
            gpu.percent[i] = GpuPercentages::missing;
            activity[i].reset();
        }
        if (!sources.vram[i])
            vram[i] = {};
    }
    if (!sources.ram) {
        memory.reset();
        swapIo.reset();
        memoryStall.reset();
        lowMemory.reset();
    }
    if (!sources.cpuDetails)
        cpuStall.reset();
    if (sources.disks.none())
        ioStall.reset();
}

HardwareInterval hardwareInterval(Milliseconds begin, Milliseconds end, const HardwareReading& before,
                                  const HardwareReading& after) {
    HardwareInterval interval{begin, end, {}};
    // Driver utilization is a sampled gauge. Hold the observed start reading only across a valid pair.
    for (std::size_t i = 0; i < GpuPercentages::capacity; ++i)
        if (after.gpu.percent[i] <= 100)
            interval.gpu.percent[i] = before.gpu.percent[i];
    auto& values = interval.measured;
    if (before.lowMemory && after.lowMemory) {
        values[Metric::lowMemory] = *before.lowMemory ? 1 : 0;
        interval.lowMemoryAtEnd = *after.lowMemory ? 1.f : 0.f;
    }
    if (before.memory && after.memory) {
        const auto& start = *before.memory;
        const auto& finish = *after.memory;
        if (start.availableBytes <= start.totalBytes && finish.availableBytes <= finish.totalBytes) {
            values[Metric::usedRam] = start.totalBytes - start.availableBytes;
            interval.usedRamAtEnd = finish.totalBytes - finish.availableBytes;
        }
        values[Metric::available] = before.memory->availableBytes;
        values[Metric::ramTotal] = before.memory->totalBytes;
        interval.availableAtEnd = after.memory->availableBytes;
        if (start.swap && finish.swap && start.swap->totalBytes && finish.swap->totalBytes) {
            values[Metric::swapUsed] = start.swap->usedBytes;
            values[Metric::swapTotal] = start.swap->totalBytes;
            values[Metric::swapFraction] = double(start.swap->usedBytes) / start.swap->totalBytes;
            interval.swapTotalAtEnd = finish.swap->totalBytes;
            interval.swapUsedAtEnd = finish.swap->usedBytes;
        }
        if (start.anonymousResidentBytes && finish.anonymousResidentBytes) {
            values[Metric::residentAnon] = static_cast<double>(*start.anonymousResidentBytes);
            interval.residentAtEnd = static_cast<double>(*finish.anonymousResidentBytes);
        }
    }
    const auto elapsed = end - begin;
    auto rates = [&](const auto& a, const auto& b, Metric input, Metric output) {
        if (a && b)
            if (auto rate = transferRates(*a, *b, elapsed)) {
                values[input] = rate->readBytesPerSecond;
                values[output] = rate->writtenBytesPerSecond;
                if (input == Metric::diskRead) {
                    values[Metric::outstandingIo] = rate->outstanding;
                    interval.outstandingAtEnd = rate->outstandingAtEnd;
                }
            }
    };
    rates(before.disk, after.disk, Metric::diskRead, Metric::diskWrite);
    rates(before.swapIo, after.swapIo, Metric::swapIn, Metric::swapOut);
    rates(before.network, after.network, Metric::receive, Metric::transmit);
    auto pressure = [&](const auto& a, const auto& b, Metric metric) {
        if (a && b)
            values[metric] = stallFraction(*a, *b, elapsed).value_or(noReading);
    };
    pressure(before.cpuStall, after.cpuStall, Metric::cpuStall);
    pressure(before.memoryStall, after.memoryStall, Metric::memoryStall);
    pressure(before.ioStall, after.ioStall, Metric::ioStall);
    return interval;
}
} // namespace procglass
