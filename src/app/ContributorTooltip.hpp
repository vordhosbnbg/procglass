#pragma once
#include "app/MetricFormat.hpp"
#include "app/TooltipText.hpp"
#include "core/WorkloadRanking.hpp"

namespace procglass {
inline void writeContributors(TooltipText& out, const WorkloadHistory* work, Milliseconds time, ContributorScope scope,
                              HoverContributors& ranking, unsigned count, bool hasReading, const char* unavailable) {
    out.technical = false;
    out.line(out.normal, "Contributors");
    const auto* frame = work ? work->at(time, contributorKind(*work, scope)) : nullptr;
    if (!work)
        out.line(out.muted, "Workload capture is off");
    else if (!hasReading)
        out.line(out.muted, "No chart measurement at this time");
    else if (!frame)
        out.line(out.muted, "No workload scan covers this time");
    else {
        out.technical = true;
        out.line(out.muted, "Scan %.2f – %.2f s", frame->begin.count() / 1000., frame->end.count() / 1000.);
        if (unavailable)
            out.line(out.normal, "%s", unavailable);
        else {
            const auto& list = ranking.prepare(*work, *frame, scope);
            const auto rows = list.rows(count);
            if (scope.resource == Resource::gpu)
                out.line(out.muted, "Last sampled SM activity per process");
            else if (scope.resource == Resource::vram)
                out.line(out.muted, "Per-process VRAM at scan end");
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
            if (rows.empty())
                out.line(out.muted, "%s",
                         list.measured ? "No positive contribution recorded"
                                       : "No attributed measurement in this scan");
        }
    }
}
inline void drawContributorTooltip(const WorkloadHistory* work, Milliseconds time, ContributorScope scope,
                                   HoverContributors& ranking, unsigned count, bool hasReading,
                                   const char* unavailable = nullptr) {
    if (!count || !ImGui::BeginTooltip())
        return;
    TooltipText out;
    writeContributors(out, work, time, scope, ranking, count, hasReading, unavailable);
    ImGui::EndTooltip();
}
} // namespace procglass
