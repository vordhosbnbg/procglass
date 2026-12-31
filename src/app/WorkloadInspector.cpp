#include "app/WorkloadInspector.hpp"
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"
#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace procglass {
namespace {
const WorkFrame* lastObservation(const WorkloadHistory& history, TimeRange selection, SubjectKind kind) {
    for (auto i = history.frameCount(kind); i > 0; --i) {
        const auto& f = history.frame(i - 1, kind);
        if (selection.begin == selection.end) {
            if (f.begin <= selection.begin && selection.begin <= f.end)
                return &f;
        } else if (f.end > selection.begin && f.begin < selection.end)
            return &f;
    }
    return nullptr;
}
const char* reason(LaneBoundary boundary) {
    switch (boundary) {
    case LaneBoundary::inherited:
        return "observed child in the same job";
    case LaneBoundary::terminalSession:
        return "direct child of the controlling terminal's session leader";
    case LaneBoundary::processGroup:
        return "leader of a separate process group";
    case LaneBoundary::unit:
        return "entry into a unit or child of init";
    case LaneBoundary::missingParent:
        return "parent identity unavailable at capture";
    case LaneBoundary::root:
        return "root of the observed tree";
    }
    return "";
}
} // namespace

void WorkloadInspector::drawIdentity(const WorkloadHistory& history, SubjectSlot slot) const {
    const auto& identity = history.metadata(slot);
    ImGui::Separator();
    if (identity.kind == SubjectKind::process) {
        {
            ValueFont values;
            ImGui::TextWrapped("PID %u  /  start %llu ticks  /  observed %.1f to %.1f s", identity.process.pid,
                               static_cast<unsigned long long>(identity.process.started),
                               identity.first.count() / 1000., identity.last.count() / 1000.);
            if (identity.invocationObserved)
                ImGui::TextDisabled("Invocation observed at %.3f s", identity.invocationObserved->count() / 1000.);
        }
        std::array<SubjectSlot, 64> ancestry;
        std::size_t count = 0;
        for (auto s = slot; s != noSubject && count < ancestry.size(); s = history.metadata(s).parent) {
            ancestry[count++] = s;
            if (s == identity.lane)
                break;
        }
        ImGui::TextUnformatted("Job");
        {
            ValueFont values;
            for (auto i = count; i > 0; --i) {
                const auto part = history.metadata(ancestry[i - 1]).name();
                const auto textWidth = ImGui::CalcTextSize(part.data(), part.data() + part.size()).x;
                if (ImGui::GetItemRectMax().x + textWidth + ImGui::GetFontSize() * 3 <
                    ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
                    ImGui::SameLine();
                ImGui::TextWrapped("%.*s%s", int(part.size()), part.data(), i > 1 ? "  >" : "");
            }
        }
        ImGui::TextWrapped("Grouped at the %s.", reason(history.metadata(identity.lane).boundary));
        if (identity.reparented)
            ImGui::TextWrapped("The job retains its original ancestry after a parent change or PID reuse.");
        ValueFont values;
        if (!identity.executable.empty())
            ImGui::TextWrapped("%s%s", identity.executable.c_str(), identity.executableClipped ? " [clipped]" : "");
        std::array<char, 385> command{};
        const auto size = std::min(identity.arguments.size(), command.size() - 1);
        for (std::size_t j = 0; j < size; ++j) {
            const char c = identity.arguments[j];
            command[j] = static_cast<unsigned char>(c) < 32 ? ' ' : c;
        }
        if (size)
            ImGui::TextWrapped("%s%s", command.data(), identity.argumentsClipped ? " [clipped]" : "");
    } else {
        ValueFont values;
        ImGui::TextWrapped("Cgroup inode %llu  /  observed %.1f to %.1f s",
                           static_cast<unsigned long long>(identity.groupId), identity.first.count() / 1000.,
                           identity.last.count() / 1000.);
    }
    if (!identity.cgroup.empty()) {
        ValueFont values;
        ImGui::TextWrapped("%s", identity.cgroup.c_str());
    } else if (identity.kind == SubjectKind::process && identity.groupId) {
        ValueFont values;
        ImGui::TextDisabled("Cgroup %llu · path unresolved", static_cast<unsigned long long>(identity.groupId));
    }
}
void WorkloadInspector::draw(const WorkloadHistory& history, TimeRange selection, bool showSwap) {
    const bool windows = history.hasWindowsProcesses();
    bool changed = false;
    if (windows) {
        changed = groups_;
        groups_ = false;
    } else {
        changed = ImGui::Checkbox("Cgroups", &groups_);
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(-1);
    changed |= ImGui::InputTextWithHint("##Workload filter", "Filter by executable, PID or unit", filter_.data(),
                                        filter_.size());
    const auto* frame = lastObservation(history, selection, groups_ ? SubjectKind::cgroup : SubjectKind::process);
    if (!frame) {
        observed_ = 0;
        ImGui::TextUnformatted(groups_ ? "No cgroup observation covers this time."
                                       : "No process observation covers this time.");
        return;
    }
    {
        ValueFont values;
        ImGui::TextWrapped("Last overlapping scan  %.2f to %.2f s", frame->begin.count() / 1000.,
                           frame->end.count() / 1000.);
    }
    int reveal = -1;
    if (changed || revealSelection_ || frame->id != observed_) {
        selectedSample_ = frame->samples.size();
        rows_.clear();
        const std::string_view needle = filter_.data();
        for (const auto& sample : frame->samples) {
            const auto& m = history.metadata(sample.subject);
            if (m.ref == selected_)
                selectedSample_ = &sample - frame->samples.data();
            if ((m.kind == SubjectKind::cgroup) != groups_)
                continue;
            if (!needle.empty() && !m.name().contains(needle) && !m.cgroup.contains(needle) &&
                !m.arguments.contains(needle)) {
                char pid[16];
                std::snprintf(pid, sizeof pid, "%u", m.process.pid);
                if (groups_ || !std::string_view(pid).contains(needle))
                    continue;
            }
            if ((changed || revealSelection_) && m.ref == selected_)
                reveal = static_cast<int>(rows_.size());
            rows_.push_back(sample.subject);
        }
        observed_ = frame->id;
    }
    bool openedIdentity = false;
    if (ImGui::BeginListBox("##Observed identities", {-1, ImGui::GetTextLineHeightWithSpacing() * 5.5f})) {
        {
            ValueFont values;
            ImGuiListClipper clip;
            clip.Begin(static_cast<int>(rows_.size()));
            if (reveal >= 0)
                clip.IncludeItemByIndex(reveal);
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                    const auto& m = history.metadata(rows_[i]);
                    const auto name = m.name(), unit = m.unit();
                    char label[1300];
                    if (groups_)
                        std::snprintf(label, sizeof label, "%s", m.cgroup.c_str());
                    else
                        std::snprintf(label, sizeof label, "%u   %.*s   %.*s", m.process.pid, int(name.size()),
                                      name.data(), int(unit.size()), unit.empty() ? "" : unit.data());
                    ImGui::PushID(int(m.ref.slot));
                    if (ImGui::Selectable("##identity", selected_ == m.ref)) {
                        openedIdentity = selected_ != m.ref;
                        selected_ = m.ref;
                        selectedSample_ = std::ranges::find(frame->samples, m.ref.slot, &WorkSample::subject) -
                                          frame->samples.begin();
                    }
                    // Draw metadata as literal text, including process names containing ImGui ID markers.
                    ImGui::SameLine();
                    ImGui::TextUnformatted(label);
                    if (i == reveal)
                        ImGui::SetScrollHereY(.5f);
                    ImGui::PopID();
                }
        }
        ImGui::EndListBox();
    }
    if (history.contains(selected_)) {
        drawIdentity(history, selected_.slot);
        if (openedIdentity || revealSelection_)
            ImGui::SetScrollHereY(.6f);
        if (selectedSample_ >= frame->samples.size()) {
            ImGui::TextUnformatted("Selected identity was absent from this scan.");
        } else {
            ValueFont values;
            const auto& row = frame->samples[selectedSample_];
            const bool process = history.metadata(selected_.slot).kind == SubjectKind::process;
            if (std::isfinite(row.cpuCores))
                ImGui::Text("CPU  %.3f cores", row.cpuCores);
            else
                ImGui::TextUnformatted("CPU  n/a");
            if (process) {
                ImGui::SameLine();
                ImGui::Text("%s  %s", windows ? "Working set" : "Resident",
                            formatValue(row.residentBytes, Unit::bytes).data());
                if (!windows && showSwap) {
                    ImGui::SameLine();
                    const auto swap = row.swapBytes(frame->coverage.source);
                    const bool estimate = frame->coverage.source == WorkloadCounterSource::bpf && std::isfinite(swap);
                    ImGui::Text("Swap  %s%s", formatValue(swap, Unit::bytes).data(), estimate ? " (estimate)" : "");
                }
            }
            ImGui::TextWrapped("%s  read %s  /  write %s",
                               windows   ? "Process charges, all disks"
                               : process ? "Task I/O, all devices"
                                         : "Cgroup I/O, selected disk",
                               formatValue(row.readRate, Unit::bytesPerSecond).data(),
                               formatValue(row.writeRate, Unit::bytesPerSecond).data());
        }
    } else if (selected_.serial)
        ImGui::TextUnformatted("Selected identity has expired.");
    // A recreated context learns its scroll bounds after its first layout.
    revealSelection_ = revealSelection_ && ImGui::IsWindowAppearing();
    const auto& c = frame->coverage;
    if (windows) {
        ImGui::TextWrapped("Observed %zu matching processes. Missed %u. Omitted %u.", rows_.size(), c.missedProcesses,
                           c.omitted);
        if (c.missingTaskCpu)
            ImGui::TextDisabled("Missing CPU time for %u process lifetimes", c.missingTaskCpu);
        if (c.cycleReadings && c.missingTaskCycles)
            ImGui::TextDisabled("Missing CPU cycles for %u process lifetimes", c.missingTaskCycles);
        if (!c.diskCharges)
            ImGui::TextDisabled("No process disk charges available for this interval.");
        else if (c.missingTaskIo)
            ImGui::TextDisabled("Missing disk charges for %u process lifetimes", c.missingTaskIo);
        ImGui::TextDisabled("Jobs use observed parent lifetimes. Command lines are unavailable.");
        if (c.missingTaskMemory)
            ImGui::TextDisabled("%u unavailable process working sets", c.missingTaskMemory);
    } else
        ImGui::TextWrapped("Observed %zu matching %s. Missed %u. Unavailable I/O for %u. Omitted %u.", rows_.size(),
                           groups_ ? "cgroups" : "processes", groups_ ? c.missedGroups : c.missedProcesses,
                           groups_ ? c.missingGroupIo : c.missingTaskIo, c.omitted);
    if (c.skew)
        ImGui::TextDisabled("%u counter discrepancies", c.skew);
    if (c.source == WorkloadCounterSource::bpf)
        ImGui::TextDisabled("BPF snapshot · %u unavailable process CPU values", c.missingTaskCpu);
    if (c.source == WorkloadCounterSource::scheduler)
        ImGui::TextDisabled("Scheduler events · membership observed while running");
    if (c.unresolvedMembership)
        ImGui::TextDisabled("%u unresolved cgroup memberships", c.unresolvedMembership);
    if (c.migratingTasks)
        ImGui::TextDisabled("Service split unknown for %u migrated processes", c.migratingTasks);
    if (windows && c.unlabeledTasks)
        ImGui::TextDisabled("%u processes with unavailable executable names", c.unlabeledTasks);
    else if (c.unlabeledTasks)
        ImGui::TextDisabled("%u processes awaiting invocation metadata", c.unlabeledTasks);
    if (c.source == WorkloadCounterSource::missing)
        ImGui::TextDisabled("Workload collector disconnected or late.");
    if (!c.processScan || (!windows && !c.groupScan))
        ImGui::TextUnformatted("One or more sources were unavailable during this scan.");
    ImGui::TextWrapped(windows ? "Processes that start and exit between samples may be absent from this capture."
                               : "Workers that start and exit between scans may appear only in a cgroup total.");
}
} // namespace procglass
