#pragma once
#include "app/ClientObservation.hpp"
#include "app/MetricFormat.hpp"
#include "core/CpuHistory.hpp"
#include "core/GraphLayout.hpp"

namespace procglass {
using namespace std::chrono_literals;
struct TrayReading {
    double value{noReading};
    Unit unit{Unit::percent};
    double cpuCapacity{};
};
inline TrayReading latestReading(const CpuHistory& cpu, const HardwareHistory& hardware, GraphRow row,
                                 Milliseconds end) {
    if (row.resource == Resource::cpu) {
        const auto parts = cpu.intervals();
        const auto part = parts[1].empty() ? parts[0] : parts[1];
        if (!part.empty() && part.back().end == end)
            return {part.back().busyFraction, Unit::percent, part.back().capacityCores};
        return {};
    }
    const auto value = [&](Metric metric) {
        double reading = noReading;
        hardware.forMetric(
            metric, row.slot,
            [&](const auto& ring) {
                if (const auto* sample = ring.at(end - 1ms); sample && sample->end == end)
                    reading = sample->endValue(metric, row.slot);
            },
            row.slot);
        return reading;
    };
    switch (row.resource) {
    case Resource::memory:
        return {value(Metric::usedRam), Unit::bytes};
    case Resource::disk:
        return {value(Metric::diskRead) + value(Metric::diskWrite), Unit::bytesPerSecond};
    case Resource::network:
        return {value(Metric::receive) + value(Metric::transmit), Unit::bytesPerSecond};
    case Resource::gpu:
        if (row.showsActivity() && row.slot == hardware.timedActivity()) {
            const auto* latest = hardware.liveActivity(row.slot, end - 1ms);
            if (row.monitor == GpuMonitor::clock)
                return {latest ? latest->clockAtEnd : noReading, Unit::megahertz};
            return {latest ? latest->activity.value(Metric::gpuBusy) : noReading, Unit::percent};
        }
        if (row.monitor == GpuMonitor::clock)
            return {value(Metric::gpuClock), Unit::megahertz};
        if (hardware.usingGpuCounters(row.slot))
            return {hardware.liveCounter(Metric::gpuExecution, row.slot, end - 1ms), Unit::percent};
        if (hardware.timedBusy(row.slot))
            return {hardware.liveBusy(row.slot, end - 1ms), Unit::percent};
        return {value(Metric::gpuBusy), Unit::percent};
    case Resource::vram:
        if (row.showsBuffers()) {
            const auto latest = hardware.latestGpuResident(row.slot);
            if (end < latest.time)
                return {hardware.valueAt(Metric::gpuResident, end, row.slot), Unit::bytes};
            return {end < latest.until ? latest.value : noReading, Unit::bytes};
        }
        return {value(Metric::vramUsed), Unit::bytes};
    case Resource::cpu:
        return {};
    }
    return {};
}

struct TrayCharges {
    const ContributorList* list{};
    Milliseconds begin{}, end{};
};
// A separate result forces the tray to label the scope and observation window.
inline TrayCharges trayCharges(HoverContributors& ranking, const WorkloadHistory& history, Resource resource,
                               Milliseconds end) {
    if (!history.hasWindowsProcesses())
        return {};
    const auto fresh = [end](const auto* frame) {
        return frame && frame->end > frame->begin && end - frame->end <= 2 * (frame->end - frame->begin);
    };
    if (resource == Resource::network) {
        const auto parts = history.network().intervals();
        const auto tail = parts[1].empty() ? parts[0] : parts[1];
        const auto* frame = !tail.empty() && tail.back().end <= end ? &tail.back() : history.network().at(end);
        if (fresh(frame) && frame->measured)
            return {&ranking.prepareNetwork(history, *frame), frame->begin, frame->end};
    } else if (resource == Resource::disk) {
        const auto& latest = history.frame(history.frameCount() - 1);
        const auto* frame = latest.end <= end ? &latest : history.at(end);
        if (fresh(frame) && frame->coverage.diskCharges)
            return {&ranking.prepare(history, *frame, {.resource = resource, .io = IoScope::allDisks}), frame->begin,
                    frame->end};
    }
    return {};
}

inline const ContributorList* trayContributors(HoverContributors& ranking, const WorkloadHistory& history,
                                               ContributorScope scope, Milliseconds end,
                                               ClientMetric metric = ClientMetric::primary) {
    // A device-wide PM session supplies no per-client DRAM counters.
    if (metric == ClientMetric::memoryActivity && history.hasWindowsProcesses())
        return nullptr;
    if (usesGpuAdapter(scope.resource) && history.hasClientObservations(scope.resource, scope.device)) {
        const auto* reading = clientObservation(history, scope, end, true).reading;
        if (!reading || !reading->available)
            return nullptr;
        const auto frames = history.frameCount();
        const auto scan = frames ? history.frame(frames - 1).end - history.frame(frames - 1).begin : 0ms;
        const auto window = std::max(clientAgeLimit(scope.resource, *reading), 2 * scan);
        if (end - (reading->interval ? reading->end : reading->begin) <= window)
            return &ranking.prepareDevice(history, *reading, scope, metric);
        return nullptr;
    }
    if (metric == ClientMetric::memoryActivity)
        return nullptr;
    const auto latest = [&](SubjectKind kind) -> const WorkFrame* {
        const auto count = history.frameCount(kind);
        if (!count)
            return nullptr;
        const auto& newest = history.frame(count - 1, kind);
        const auto* frame = newest.end <= end ? &newest : history.at(end, kind);
        if (!frame || end - frame->end > std::max(1000ms, 2 * (frame->end - frame->begin)))
            return nullptr;
        const bool scanned = kind == SubjectKind::process ? frame->coverage.processScan : frame->coverage.groupScan;
        return scanned ? frame : nullptr;
    };
    if (!scope.lane.serial && (scope.resource == Resource::network || scope.resource == Resource::disk)) {
        if (const auto* frame = latest(SubjectKind::process); frame && jobTransfers(*frame, scope))
            return &ranking.prepare(history, *frame, scope);
        if (scope.resource == Resource::network)
            return nullptr;
    }
    const auto* frame = latest(contributorKind(history, scope));
    return frame ? &ranking.prepare(history, *frame, scope) : nullptr;
}
} // namespace procglass
