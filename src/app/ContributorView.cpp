#include "app/ContributorView.hpp"
#include "app/MetricFormat.hpp"
#include "app/Typography.hpp"
#include <cmath>
#include <imgui.h>

namespace procglass {
std::optional<Milliseconds> ContributorView::draw(const WorkloadHistory& work, const HardwareHistory& hardware,
                                                  Milliseconds latest, TimeRange selection, TimeRange viewport,
                                                  Milliseconds cursor, Resource resource, bool dragging,
                                                  std::optional<Milliseconds>& hover, const PlotPalette& colors,
                                                  int peakLabels, int hoverContributors, ChartPainter* painter,
                                                  bool retain, std::size_t device, TextMotion motion) {
    if (detailResource_ != resource || detailDevice_ != device)
        detailOpen_ = false;
    if (!dragging || !rankedRange_)
        rankedRange_ = selection;
    const bool network = resource == Resource::network;
    const bool point = rankedRange_->begin == rankedRange_->end;
    const auto chargeScope = network ? IoScope::allInterfaces : IoScope::allDisks;
    const bool linuxMemory = resource == Resource::memory && !work.hasWindowsProcesses();
    const bool swap = linuxMemory && hardware.hasSwap();
    const bool windowsCpu = resource == Resource::cpu && work.hasWindowsProcesses();
    const auto prepareRanking = [&] {
        ranking_.prepare(work, hardware, latest, rankedRange_->begin, rankedRange_->end, resource, device,
                         IoScope::device, windowsCpu && rankByCycles_ ? CpuMetric::cycles : CpuMetric::time,
                         swap ? memoryMetric_ : MemoryMetric::resident);
    };
    if (detailOpen_) {
        if (ImGui::SmallButton("Back to contributors") ||
            (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && ImGui::Shortcut(ImGuiKey_Backspace))) {
            detailOpen_ = false;
            restoreRowFocus_ = ImGui::GetIO().NavVisible;
        } else {
            if (detailCharges_ && work.contains(selected_)) {
                charges_.prepare(work, hardware, latest, rankedRange_->begin, rankedRange_->end, resource,
                                 primaryIoDevice, chargeScope);
                const auto leader = charges_.busiestMember(selected_.slot);
                ImGui::TextWrapped("%s · %.3f to %.3f s%s", network ? "All interfaces including loopback" : "All disks",
                                   charges_.begin().count() / 1000., charges_.end().count() / 1000.,
                                   charges_.partial() ? " · partial" : "");
                const auto describe = [&](const char* label, SubjectSlot slot) {
                    if (slot == noSubject)
                        return;
                    const auto& member = work.metadata(slot);
                    const auto io = charges_.memberIo(slot);
                    const auto unit = point ? Unit::bytesPerSecond : Unit::bytes;
                    if (io.total() > 0)
                        ImGui::TextWrapped("%s · %.*s PID %u · %s %s · %s %s", label, int(member.name().size()),
                                           member.name().data(), member.process.pid, network ? "received" : "read",
                                           formatValue(io.input, unit).data(), network ? "sent" : "written",
                                           formatValue(io.output, unit).data());
                    else
                        ImGui::TextWrapped("%s · PID %u · no positive charge recorded", label, member.process.pid);
                };
                if (leader == noSubject)
                    ImGui::TextDisabled("No positive charge recorded for this job.");
                describe(charges_.tiedForBusiest(selected_.slot) ? "Busiest worker (tie)" : "Busiest worker", leader);
                const auto member = details_.member();
                if (work.contains(member) && member.slot != leader)
                    describe("Selected worker", member.slot);
            }
            if (work.hasWindowsProcesses() && work.contains(selected_) &&
                (resource == Resource::cpu || resource == Resource::memory)) {
                prepareRanking();
                const auto leader = ranking_.busiestMember(selected_.slot);
                if (leader != noSubject) {
                    const auto& worker = work.metadata(leader);
                    ImGui::TextWrapped(
                        "%s%s · %.*s PID %u%s%s", windowsCpu && rankByCycles_ ? "Most CPU cycles" : "Busiest worker",
                        ranking_.tiedForBusiest(selected_.slot) ? " (tie)" : "", int(worker.name().size()),
                        worker.name().data(), worker.process.pid, ranking_.partial() ? " · partial" : "",
                        ranking_.estimatedCycles() ? " · estimated" : "");
                } else if (windowsCpu && rankByCycles_)
                    ImGui::TextDisabled("No positive cycle count for this job.");
                if (windowsCpu && rankByCycles_)
                    ImGui::TextDisabled("The CPU track shows time in cores.");
            }
            return details_.draw(work, viewport, selection, cursor, hover, colors, peakLabels, hoverContributors,
                                 painter, retain, hardware.hasSwap(),
                                 resource == Resource::memory ? memoryMetric_ : MemoryMetric::resident, motion);
        }
    }
    if (swap) {
        ImGui::TextUnformatted("Rank by");
        ImGui::SameLine();
        if (ImGui::RadioButton("RSS", memoryMetric_ == MemoryMetric::resident))
            memoryMetric_ = MemoryMetric::resident;
        ImGui::SameLine();
        if (ImGui::RadioButton("Swap", memoryMetric_ == MemoryMetric::swap))
            memoryMetric_ = MemoryMetric::swap;
    }
    prepareRanking();
    if (windowsCpu && (ranking_.hasCpuCycles() || rankByCycles_) &&
        ImGui::Checkbox("Rank by CPU cycles", &rankByCycles_))
        prepareRanking();
    const bool cycles = windowsCpu && rankByCycles_;
    bool allDevices = false;
    if (work.hasWindowsProcesses() && (network || resource == Resource::disk)) {
        charges_.prepare(work, hardware, latest, rankedRange_->begin, rankedRange_->end, resource, primaryIoDevice,
                         chargeScope);
        if (charges_.observed().count()) {
            auto& showAll = network ? showAllInterfaces_ : showAllDisks_;
            if (ranking_.processTransfers())
                ImGui::Checkbox(network ? "Show process charges across all interfaces"
                                        : "Show process charges across all disks",
                                &showAll);
            else
                ImGui::TextWrapped("%s", network ? "No process attribution for this interface."
                                                 : "No process attribution for this physical disk.");
            allDevices = !ranking_.processTransfers() || showAll;
        }
    }
    const auto& ranking = allDevices ? charges_ : ranking_;
    if (!allDevices && work.hasWindowsProcesses() && !ranking.processTransfers() &&
        (resource == Resource::network || resource == Resource::disk)) {
        ImGui::TextWrapped(
            "%s", resource == Resource::disk
                      ? "Windows recorded physical disk totals without identifying the issuing processes."
                      : "Windows recorded interface totals without identifying the sending or receiving processes.");
        return {};
    }
    if (!allDevices && !ranking.processTransfers() &&
        (resource == Resource::network || (resource == Resource::disk && device != primaryIoDevice))) {
        ImGui::TextWrapped("Per-process activity is unavailable for this device and interval.");
        return {};
    }
    const auto unit = cycles                      ? Unit::cycles
                      : resource == Resource::cpu ? Unit::coreSeconds
                      : allDevices && point       ? Unit::bytesPerSecond
                                                  : Unit::bytes;
    const auto rows = ranking.rows();
    const auto total = ranking.attributed();
    {
        ValueFont values;
        ImGui::TextWrapped("Contributors   %.2f to %.2f s   /   %.2f s scanned", ranking.begin().count() / 1000.,
                           ranking.end().count() / 1000., ranking.observed().count() / 1000.);
    }
    if (dragging)
        ImGui::TextDisabled("Release to rank the selected interval.");
    if (allDevices || ranking.processTransfers()) {
        ImGui::TextWrapped("%s by job · %s",
                           allDevices && network           ? "All interfaces including loopback · received + sent"
                           : allDevices                    ? "All disks · read + write charges"
                           : resource == Resource::network ? "TCP/UDP received + sent"
                                                           : "Block submissions",
                           formatValue(total, unit).data());

    } else if (cycles) {
        if (ranking.hasCpuCycles()) {
            ImGui::TextWrapped("Attributed %s · independent of CPU time", formatValue(total, unit).data());
            if (ranking.estimatedCycles())
                ImGui::TextDisabled("Estimates include a fraction of each partially selected scan.");
        } else {
            ImGui::TextDisabled("CPU cycles unavailable for this selection.");
            return {};
        }
    } else if (swap) {
        ImGui::TextWrapped("Mean per job over observed scans. RSS can include shared pages more than once. "
                           "Swap covers private anonymous pages.");
        if (!ranking.memory().observed(MemoryMetric::swap).count()) {
            ImGui::TextDisabled("No process swap readings in this selection.");
            if (memoryMetric_ == MemoryMetric::swap)
                return {};
        } else if (ranking.memory().estimated())
            ImGui::TextDisabled("BPF swap readings are estimates.");
    } else if (resource == Resource::memory)
        ImGui::TextWrapped("Mean sum of %s per job during observed time. Shared pages can count more than once.",
                           work.hasWindowsProcesses() ? "working sets" : "process RSS values");
    else {
        {
            ValueFont values;
            const auto machine = ranking.machine();
            if (std::isfinite(machine))
                ImGui::TextWrapped("Machine %s    Attributed %s    %s %s", formatValue(machine, unit).data(),
                                   formatValue(total, unit).data(),
                                   machine >= total ? "Unattributed" : "Above machine total",
                                   formatValue(std::abs(machine - total), unit).data());
            else
                ImGui::TextWrapped("Attributed %s. Machine coverage is incomplete for this selection.",
                                   formatValue(total, unit).data());
        }
        if (resource == Resource::disk)
            ImGui::TextDisabled("Selected-device reads and writes by service or scope.");
    }
    if (windowsCpu && rows.size() > 1 && rows[0].amount == rows[1].amount)
        ImGui::TextDisabled("%s", cycles ? "Tied jobs by CPU cycles" : "Tied jobs by CPU time");
    if (ranking.partial())
        ImGui::TextDisabled("Partial process coverage");
    if (rows.empty()) {
        ImGui::TextUnformatted("No positive contribution was observed in this selection.");
        return {};
    }
    const size_t shown = expanded_ ? rows.size() : std::min<size_t>(5, rows.size());
    const float height = (std::min<size_t>(shown, 8) + .5f) * ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginListBox("##Contributors", {-1, height})) {
        {
            ValueFont values;
            ImGuiListClipper clip;
            clip.Begin(static_cast<int>(shown));
            if (restoreRowFocus_) {
                const auto found = std::ranges::find(rows.first(shown), selected_, &Contribution::subject);
                if (found != rows.first(shown).end())
                    clip.IncludeItemByIndex(static_cast<int>(found - rows.begin()));
            }
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                    const auto& row = rows[i];
                    const auto& m = work.metadata(row.subject.slot);
                    const auto name = m.name();
                    const auto formatted = formatValue(row.amount, unit);
                    ImGui::PushID(int(row.subject.slot));
                    if (restoreRowFocus_ && selected_ == row.subject) {
                        ImGui::SetKeyboardFocusHere();
                        ImGui::SetScrollHereY(.5f);
                    }
                    if (ImGui::Selectable("##lane", selected_ == row.subject)) {
                        selected_ = row.subject;
                        detailOpen_ = true;
                        detailCharges_ = allDevices;
                        detailResource_ = resource;
                        detailDevice_ = device;
                        details_.open(selected_);
                    }
                    ImGui::SameLine();
                    if (swap) {
                        const auto rss = ranking.memory().value(row.subject.slot, MemoryMetric::resident);
                        const auto swapped = ranking.memory().value(row.subject.slot, MemoryMetric::swap);
                        ImGui::Text("RSS %10s   Swap %10s   %.*s   PID %u", formatValue(rss, unit).data(),
                                    formatValue(swapped, unit).data(), int(name.size()), name.data(), m.process.pid);
                    } else if (m.kind == SubjectKind::process)
                        ImGui::Text("%5.1f%%   %s   %.*s   PID %u", 100 * row.amount / total, formatted.data(),
                                    int(name.size()), name.data(), m.process.pid);
                    else
                        ImGui::Text("%5.1f%%   %s   %.*s", 100 * row.amount / total, formatted.data(), int(name.size()),
                                    name.data());
                    ImGui::PopID();
                }
            restoreRowFocus_ = false;
        }
        ImGui::EndListBox();
    }
    if (rows.size() > 5) {
        double rest = total;
        for (size_t i = 0; i < 5; ++i)
            rest -= rows[i].amount;
        if (ImGui::SmallButton(expanded_ ? "Show top five" : "Show all"))
            expanded_ = !expanded_;
        ImGui::SameLine();
        ValueFont values;
        ImGui::Text("%zu other contributors together   %s   (%.1f%% of attributed)", rows.size() - 5,
                    formatValue(rest, unit).data(), 100 * rest / total);
    }
    if (work.contains(selected_)) {
        const auto& m = work.metadata(selected_.slot);
        ValueFont values;
        ImGui::Text("Selected   %.*s   /   observed %.2f to %.2f s", int(m.name().size()), m.name().data(),
                    m.first.count() / 1000., m.last.count() / 1000.);
    } else if (selected_.serial)
        ImGui::TextUnformatted("Selected workload has expired.");
    return {};
}
} // namespace procglass
