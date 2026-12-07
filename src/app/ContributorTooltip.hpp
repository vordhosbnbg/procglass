#pragma once
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"
#include "core/WorkloadRanking.hpp"

namespace procglass {
inline void drawContributorTooltip(const WorkloadHistory* work, Milliseconds time, ContributorScope scope,
                                   HoverContributors& ranking, unsigned count, bool hasReading,
                                   const char* unavailable = nullptr) {
    if (!count || !ImGui::BeginTooltip())
        return;
    ImGui::TextUnformatted("Contributors");
    const auto* frame = work ? work->at(time) : nullptr;
    if (!work)
        ImGui::TextDisabled("Workload capture is off");
    else if (!hasReading)
        ImGui::TextDisabled("No chart measurement at this time");
    else if (!frame)
        ImGui::TextDisabled("No workload scan covers this time");
    else {
        ValueFont font;
        ImGui::TextDisabled("Scan %.2f – %.2f s", frame->begin.count() / 1000., frame->end.count() / 1000.);
        if (unavailable)
            ImGui::TextUnformatted(unavailable);
        else {
            const auto& list = ranking.prepare(*work, *frame, scope);
            const auto rows = list.rows(count);
            if (scope.resource == Resource::gpu)
                ImGui::TextDisabled("Last sampled SM activity per process");
            else if (scope.resource == Resource::vram)
                ImGui::TextDisabled("Per-process VRAM at scan end");
            const auto unit = scope.resource == Resource::cpu    ? Unit::cores
                              : scope.resource == Resource::disk ? Unit::bytesPerSecond
                              : scope.resource == Resource::gpu  ? Unit::percent
                                                                 : Unit::bytes;
            for (const auto& entry : rows) {
                const auto& m = work->metadata(entry.subject.slot);
                const auto name = m.name();
                const auto value = formatValue(entry.amount, unit);
                if (m.kind == SubjectKind::process)
                    ImGui::Text("%.*s  PID %u   %s", int(name.size()), name.data(), m.process.pid, value.data());
                else
                    ImGui::Text("%.*s   %s", int(name.size()), name.data(), value.data());
            }
            if (rows.empty())
                ImGui::TextDisabled("%s", list.measured ? "No positive contribution recorded"
                                                        : "No attributed measurement in this scan");
        }
    }
    ImGui::EndTooltip();
}
} // namespace procglass
