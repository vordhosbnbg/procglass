#pragma once
#include "app/MetricFormat.hpp"
#include "app/TooltipText.hpp"
#include "core/WorkloadRanking.hpp"

namespace procglass {
inline const DeviceWorkFrame* deviceContributorsAt(const WorkloadHistory* work, ContributorScope scope,
                                                   const HardwareInterval* interval) {
    return work && interval ? work->deviceAt(scope.resource, scope.device, interval->begin, interval->end) : nullptr;
}
inline void writeContributors(TooltipText& out, const WorkloadHistory* work, Milliseconds time, ContributorScope scope,
                              HoverContributors& ranking, unsigned count, bool hasReading, const char* unavailable,
                              const DeviceWorkFrame* device = nullptr) {
    out.technical = false;
    out.line(out.normal, "Contributors");
    const bool timedDevice = work && work->hasClientObservations(scope.resource, scope.device);
    const auto* frame = work && !timedDevice ? work->at(time, contributorKind(*work, scope)) : nullptr;
    if (!work)
        out.line(out.muted, "Workload capture is off");
    else if (!hasReading)
        out.line(out.muted, "No chart measurement at this time");
    else if (timedDevice && !device)
        out.line(out.muted, "No client observation in this interval");
    else if (!frame && !device)
        out.line(out.muted, "No workload scan covers this time");
    else {
        out.technical = true;
        if (device)
            out.line(out.muted, "Observed at %.3f s", device->begin.count() / 1000000.);
        else
            out.line(out.muted, "Scan %.2f – %.2f s", frame->begin.count() / 1000., frame->end.count() / 1000.);
        if (unavailable)
            out.line(out.normal, "%s", unavailable);
        else {
            const auto& list =
                device ? ranking.prepareDevice(*work, *device, scope) : ranking.prepare(*work, *frame, scope);
            const auto rows = list.rows(count);
            if (scope.resource == Resource::gpu)
                out.line(out.muted, "Sampled SM activity per process");
            else if (scope.resource == Resource::vram)
                out.line(out.muted, "Per-process VRAM snapshot");
            const auto unit = scope.resource == Resource::cpu    ? Unit::cores
                              : scope.resource == Resource::disk ? Unit::bytesPerSecond
                              : scope.resource == Resource::gpu  ? Unit::percent
                                                                 : Unit::bytes;
            for (const auto& entry : rows) {
                const auto& m = work->metadata(entry.subject.slot);
                const auto name = m.name();
                const auto value = formatValue(entry.amount, unit);
                if (m.kind == SubjectKind::process)
                    out.line(out.normal, "%.*s  PID %u   %s", int(name.size()), name.data(), m.process.pid,
                             value.data());
                else
                    out.line(out.normal, "%.*s   %s", int(name.size()), name.data(), value.data());
            }
            if (list.partial)
                out.line(out.muted, "Partial client measurement");
            if (list.unresolved)
                out.line(out.muted, "%u clients with unresolved lifetimes", list.unresolved);
            if (list.omitted)
                out.line(out.muted, "%u readings omitted", list.omitted);
            if (rows.empty() && !list.unresolved)
                out.line(out.muted, "%s",
                         list.measured ? "No positive contribution recorded" : "No attributed measurement");
        }
    }
}
inline void drawContributorTooltip(const WorkloadHistory* work, Milliseconds time, ContributorScope scope,
                                   HoverContributors& ranking, unsigned count, bool hasReading,
                                   const char* unavailable = nullptr, const HardwareInterval* interval = nullptr) {
    if (!count || !ImGui::BeginTooltip())
        return;
    TooltipText out;
    writeContributors(out, work, time, scope, ranking, count, hasReading, unavailable,
                      deviceContributorsAt(work, scope, interval));
    ImGui::EndTooltip();
}
} // namespace procglass
