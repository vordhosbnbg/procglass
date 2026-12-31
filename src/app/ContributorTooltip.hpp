#pragma once
#include "app/ClientObservation.hpp"
#include "app/ContributorName.hpp"
#include "app/MetricFormat.hpp"
#include "app/TimelineView.hpp"
#include "app/TooltipText.hpp"

namespace procglass {
struct ContributorObservation {
    const WorkFrame* scan{};
    const DeviceWorkFrame* device{};
    std::optional<TimeRange> highlight{};
    bool allDisks{};
    const NetworkFrame* network{};
};
inline ContributorObservation hoveredContributors(const WorkloadHistory* work, ContributorScope scope,
                                                  Milliseconds time, TimeRange viewport, bool hasReading,
                                                  HoverContributors& ranking) {
    ContributorObservation result;
    if (!work || !hasReading)
        return result;
    const auto highlight = [&](Milliseconds begin, Milliseconds end) -> std::optional<TimeRange> {
        begin = std::max(begin, viewport.begin);
        end = std::min(end, viewport.end);
        return end > begin ? std::optional<TimeRange>{{begin, end}} : std::nullopt;
    };
    if (!scope.lane.serial && (scope.resource == Resource::disk || scope.resource == Resource::network)) {
        const auto* frame = work->at(time, SubjectKind::process);
        if (frame &&
            (jobTransfers(*frame, scope) || (scope.resource == Resource::disk && frame->coverage.diskCharges))) {
            result.allDisks = !jobTransfers(*frame, scope);
            result.scan = frame;
            result.highlight = highlight(frame->begin, frame->end);
            return result;
        }
        if (scope.resource == Resource::network && work->hasWindowsProcesses()) {
            result.network = work->network().at(time);
            if (result.network && result.network->measured)
                result.highlight = highlight(result.network->begin, result.network->end);
            return result;
        }
    }
    if (work->hasClientObservations(scope.resource, scope.device)) {
        const auto [reading, next] = clientObservation(*work, scope, time);
        result.device = reading;
        if (reading && reading->available) {
            auto end = next ? std::chrono::ceil<Milliseconds>(next->begin) : viewport.end;
            if (reading->interval)
                end = std::chrono::ceil<Milliseconds>(reading->end);
            else if (work->hasWindowsProcesses() || scope.gpuBuffers)
                end = std::min(end, std::chrono::ceil<Milliseconds>(reading->begin) +
                                        clientAgeLimit(scope.resource, *reading));
            result.highlight = highlight(std::chrono::ceil<Milliseconds>(reading->begin), end);
        }
    } else {
        const auto kind = contributorKind(*work, scope);
        result.scan = work->at(time, kind);
        if (result.scan && (scope.resource == Resource::memory || scope.resource == Resource::disk)) {
            const auto& coverage = result.scan->coverage;
            const bool scanned = kind == SubjectKind::process ? coverage.processScan : coverage.groupScan;
            if (scanned && ranking.prepare(*work, *result.scan, scope).measured)
                result.highlight = highlight(result.scan->begin, result.scan->end);
        } else if (const auto count = work->frameCount(kind);
                   scope.resource == Resource::cpu && kind == SubjectKind::process && count) {
            if (result.scan &&
                (result.scan->coverage.source == WorkloadCounterSource::procfs ||
                 result.scan->coverage.source == WorkloadCounterSource::windows) &&
                result.scan->coverage.processScan) {
                result.highlight = highlight(result.scan->begin, result.scan->end);
                return result;
            }
            const auto& latest = work->frame(count - 1, kind);
            const auto* frame = !result.scan && latest.end <= time ? &latest : result.scan;
            if (frame && frame->begin < frame->end && frame->coverage.processScan &&
                (frame->coverage.source == WorkloadCounterSource::bpf ||
                 frame->coverage.source == WorkloadCounterSource::scheduler)) {
                result.scan = frame;
                result.highlight = highlight(frame->begin, frame == &latest ? viewport.end : frame->end);
            }
        }
    }
    return result;
}
inline const DeviceWorkFrame* selectedClients(const WorkloadHistory& work, ContributorScope scope,
                                              const HardwareHistory& history, TimeRange selected) {
    if (selected.begin != selected.end)
        return work.deviceAt(scope.resource, scope.device, selected.begin, selected.end);
    const auto* interval = history.at(selected.begin);
    if (scope.gpuBuffers)
        return clientObservation(work, scope, selected.begin).reading;
    if (work.hasWindowsProcesses())
        return interval ? clientObservation(work, scope, selected.begin).reading : nullptr;
    const auto begin = interval ? interval->begin : selected.begin;
    const auto end = interval ? interval->end : selected.begin + Milliseconds{1};
    return work.deviceAt(scope.resource, scope.device, begin, end);
}
inline void writeContributors(TooltipText& out, const WorkloadHistory* work, ContributorScope scope,
                              HoverContributors& ranking, unsigned count, bool hasReading, const char* unavailable,
                              const ContributorObservation& observation, HoverContributors* cycleRanking = nullptr) {
    out.technical = false;
    out.line(out.normal, "Contributors");
    if (scope.gpuBuffers)
        out.line(out.muted, "Visible GPU clients in system RAM · shared buffers may repeat");
    const auto* frame = observation.scan;
    const auto* device = observation.device;
    const auto* network = observation.network;
    if (network) {
        if (scope.io == IoScope::device)
            out.line(out.muted, "No process attribution for this interface");
        scope.device = primaryIoDevice;
        scope.io = IoScope::allInterfaces;
    }
    if (observation.allDisks) {
        if (scope.io == IoScope::device)
            out.line(out.muted, "No process attribution for this physical disk");
        scope.device = primaryIoDevice;
        scope.io = IoScope::allDisks;
    }
    if (!work)
        out.line(out.muted, "Workload capture is off");
    else if (!hasReading)
        out.line(out.muted, "No chart measurement at this time");
    else if (work->hasWindowsProcesses() && scope.io == IoScope::device &&
             (scope.resource == Resource::disk || scope.resource == Resource::network) &&
             (!frame || !jobTransfers(*frame, scope)))
        out.line(out.muted, "%s",
                 scope.resource == Resource::disk ? "No process attribution for this physical disk"
                                                  : "No process attribution for this interface");
    else if ((device && !device->available) ||
             (!device && (work->hasClientObservations(scope.resource, scope.device) ||
                          (usesGpuAdapter(scope.resource) && work->hasWindowsProcesses()))))
        out.line(out.muted, "No client observation in this interval");
    else if (!frame && !device && !network)
        out.line(out.muted, "No workload scan covers this time");
    else {
        out.technical = true;
        if (network) {
            out.line(out.muted, "All interfaces · includes loopback");
            out.line(out.muted, "Scan %.3f – %.3f s", network->begin.count() / 1000., network->end.count() / 1000.);
            out.line(out.muted, "%u measured · %u denied · %u missing", network->measured, network->denied,
                     network->missing);
            if (network->exited)
                out.line(out.muted, "%u read after exit · later charges may be missing", network->exited);
        } else if (device && device->interval)
            out.line(out.muted, "Engine window %.3f – %.3f s", device->begin.count() / 1000000.,
                     device->end.count() / 1000000.);
        else if (device && device->period.count())
            out.line(out.muted, "Observed at %.3f s · %lld ms target", device->begin.count() / 1000000.,
                     static_cast<long long>(device->period.count()));
        else if (device)
            out.line(out.muted, "Observed at %.3f s", device->begin.count() / 1000000.);
        else
            out.line(out.muted, "Scan %.2f – %.2f s", frame->begin.count() / 1000., frame->end.count() / 1000.);
        const bool transfers = frame && jobTransfers(*frame, scope);
        if (scope.io == IoScope::allDisks)
            out.line(out.muted, "Process charges · all disks · read + write");
        if (transfers)
            out.line(out.muted, "%s",
                     scope.resource == Resource::network ? "TCP/UDP · received + sent"
                                                         : "Block submissions · read + write");
        if (unavailable && !transfers && !network)
            out.line(out.normal, "%s", unavailable);
        else {
            const auto unit = scope.resource == Resource::cpu ? Unit::cores
                              : scope.resource == Resource::disk || scope.resource == Resource::network
                                  ? Unit::bytesPerSecond
                              : scope.resource == Resource::gpu ? Unit::percent
                                                                : Unit::bytes;
            const auto writeRows = [&](const ContributorList& list) {
                const auto rows = list.rows(count);
                ContributorName label;
                for (const auto& entry : rows) {
                    const auto& m = work->metadata(entry.subject.slot);
                    const auto name = label.format(*work, ranking, entry.subject.slot);
                    const auto value = formatValue(entry.amount, unit);
                    if (scope.resource == Resource::memory && scope.includeSwap && !work->hasWindowsProcesses() &&
                        ranking.memory().observed(MemoryMetric::swap).count()) {
                        const auto rss = ranking.memory().value(m.ref.slot, MemoryMetric::resident);
                        const auto swap = ranking.memory().value(m.ref.slot, MemoryMetric::swap);
                        out.line(out.normal, "%.*s  PID %u   RSS %s   Swap %s", int(name.size()), name.data(),
                                 m.process.pid, formatValue(rss, unit).data(), formatValue(swap, unit).data());
                    } else if (m.kind == SubjectKind::process) {
                        const auto pidLabel = ranking.busiestMember(m.ref.slot) == m.ref.slot ? "PID" : "Job PID";
                        out.line(out.normal, "%.*s  %s %u   %s%s", int(name.size()), name.data(), pidLabel,
                                 m.process.pid, value.data(),
                                 work->hasWindowsProcesses() && ranking.tiedForBusiest(m.ref.slot) ? " · tied workers"
                                                                                                   : "");
                        if (network)
                            if (const auto* leader = ranking.networkLeader(*work, *network, m.ref.slot))
                                out.line(out.muted, "PID %u · received %s · sent %s",
                                         work->metadata(leader->subject).process.pid,
                                         formatValue(leader->received, unit).data(),
                                         formatValue(leader->sent, unit).data());
                    } else
                        out.line(out.normal, "%.*s   %s", int(name.size()), name.data(), value.data());
                }
                if (list.partial)
                    out.line(out.muted, "%s",
                             !device && (transfers || scope.resource == Resource::memory ||
                                         scope.io != IoScope::device || work->hasWindowsProcesses())
                                 ? "Partial process coverage"
                                 : "Partial client measurement");
                if (list.unresolved)
                    out.line(out.muted, "%u clients with unresolved lifetimes", list.unresolved);
                if (list.omitted)
                    out.line(out.muted, "%u readings omitted", list.omitted);
                if (rows.empty() && !list.unresolved)
                    out.line(out.muted, "%s",
                             list.measured ? "No positive contribution recorded" : "No attributed measurement");
            };
            const auto& primary = network  ? ranking.prepareNetwork(*work, *network)
                                  : device ? ranking.prepareDevice(*work, *device, scope)
                                           : ranking.prepare(*work, *frame, scope);
            if (scope.gpuCounters && device && !work->hasWindowsProcesses()) {
                out.line(out.muted, "Execution · sampled SM activity");
                writeRows(primary);
                out.line(out.muted, "DRAM BW · sampled memory activity");
                writeRows(ranking.prepareDevice(*work, *device, scope, ClientMetric::memoryActivity));
            } else {
                if (scope.resource == Resource::gpu)
                    out.line(out.muted, "%s",
                             work->hasWindowsProcesses() ? "WDDM · busiest engine per process"
                                                         : "Sampled SM activity per process");
                else if (scope.resource == Resource::vram)
                    out.line(out.muted, "%s",
                             scope.gpuBuffers              ? "Resident GPU buffers per process"
                             : work->hasWindowsProcesses() ? "WDDM · dedicated bytes per process"
                                                           : "Per-process VRAM snapshot");
                else if (scope.resource == Resource::memory && work->hasWindowsProcesses())
                    out.line(out.muted, "Job working sets · shared pages may repeat");
                else if (scope.resource == Resource::memory && scope.includeSwap) {
                    if (scope.memory == MemoryMetric::swap && !primary.measured) {
                        out.line(out.muted, "Process swap readings unavailable");
                        return;
                    }
                    out.line(out.muted, "Ranked by %s%s", scope.memory == MemoryMetric::swap ? "swap" : "RSS",
                             ranking.memory().estimated() ? " · estimated swap" : "");
                }
                if (frame && frame->coverage.source == WorkloadCounterSource::windows &&
                    scope.resource == Resource::cpu && !scope.lane.serial && primary.tiedForFirst())
                    out.line(out.muted, "Tied jobs by CPU time");
                writeRows(primary);
                if (cycleRanking && frame && scope.resource == Resource::cpu && !scope.lane.serial &&
                    frame->coverage.source == WorkloadCounterSource::windows) {
                    scope.cpu = CpuMetric::cycles;
                    const auto& cycles = cycleRanking->prepare(*work, *frame, scope);
                    if (cycles.count) {
                        out.line(out.muted, "Jobs by CPU cycles%s%s", cycles.partial ? " · partial" : "",
                                 frame->observedPeriod != frame->end - frame->begin ? " · estimated" : "");
                        ContributorName label;
                        for (const auto& entry : cycles.rows(count)) {
                            const auto job = entry.subject.slot;
                            const auto name = label.format(*work, *cycleRanking, job);
                            const auto& member = work->metadata(cycleRanking->busiestMember(job));
                            out.line(out.normal, "%.*s  PID %u   %s%s", int(name.size()), name.data(),
                                     member.process.pid, formatValue(entry.amount, Unit::cycles).data(),
                                     cycleRanking->tiedForBusiest(job) ? " · tied workers" : "");
                        }
                    }
                }
            }
        }
    }
}
inline void drawContributorTooltip(const WorkloadHistory* work, ContributorScope scope, HoverContributors& ranking,
                                   unsigned count, bool hasReading, const char* unavailable,
                                   const ContributorObservation& observation,
                                   HoverContributors* cycleRanking = nullptr) {
    if (!count || !ImGui::BeginTooltip())
        return;
    TooltipText out;
    writeContributors(out, work, scope, ranking, count, hasReading, unavailable, observation, cycleRanking);
    ImGui::EndTooltip();
}
} // namespace procglass
