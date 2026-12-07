#include "app/WorkloadTrackView.hpp"
#include "app/ChartReadouts.hpp"
#include "app/ContributorTooltip.hpp"
#include "app/FrameWork.hpp"
#include "app/PeakLabels.hpp"
#include "app/Typography.hpp"
#include <cmath>
#include <cstdio>
#include <imgui.h>

namespace procglass {
namespace {
std::array<char, 128> memberLabel(const SubjectInfo& m) {
    std::array<char, 128> label;
    const auto name = m.name();
    if (m.kind == SubjectKind::process)
        std::snprintf(label.data(), label.size(), "%.*s   PID %u", int(name.size()), name.data(), m.process.pid);
    else
        std::snprintf(label.data(), label.size(), "%.*s", int(name.size()), name.data());
    return label;
}
} // namespace

// Input addresses the plot in the last displayed layout. Consume its bounds once,
// so a collapsed, expired or scrolled-away track cannot capture a later gesture.
std::optional<PlotHit> WorkloadTrackView::takePlotHit() {
    const auto left = plotMin_.x, width = plotMax_.x - left;
    const bool hit = width > 0 && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(plotMin_, plotMax_);
    plotMax_ = plotMin_;
    return hit ? std::optional<PlotHit>{{(ImGui::GetIO().MousePos.x - left) / width, width}} : std::nullopt;
}
void WorkloadTrackView::open(SubjectRef lane) {
    focusMember_ = ImGui::GetIO().NavVisible;
    if (lane_ == lane)
        return;
    lane_ = lane;
    member_ = {};
    expanded_ = {};
}
void WorkloadTrackView::chooseMember(const WorkloadHistory& work) {
    const auto whole = work.metadata(lane_.slot).kind == SubjectKind::process ? "Whole job" : "Whole unit";
    const auto name = work.contains(member_) ? memberLabel(work.metadata(member_.slot)) : std::array<char, 128>{};
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 28.f));
    if (focusMember_) {
        ImGui::SetKeyboardFocusHere();
        focusMember_ = false;
    }
    ValueFont values;
    if (!ImGui::BeginCombo("##Workload member", member_.serial ? (name[0] ? name.data() : "Expired identity") : whole))
        return;
    if (ImGui::Selectable(whole, !member_.serial))
        member_ = {};
    const auto groups = tracks_.groups();
    // Only the open sibling group contributes additional rows to this virtual list.
    unsigned openIndex = groups.size(), extra = 0;
    for (unsigned i = 0; i < groups.size(); ++i)
        if (groups[i].count > 1 && work.metadata(tracks_.memberAt(groups[i].first)).ref == expanded_) {
            openIndex = i;
            extra = groups[i].count;
            break;
        }
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(groups.size() + extra));
    while (clip.Step())
        for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
            const auto r = static_cast<unsigned>(row);
            const bool child = r > openIndex && r <= openIndex + extra;
            const unsigned groupIndex = child ? openIndex : (r > openIndex ? r - extra : r);
            const auto& group = groups[groupIndex];
            const auto slot = tracks_.memberAt(group.first + (child ? r - openIndex - 1 : 0));
            const auto& m = work.metadata(slot);

            const bool header = group.count > 1 && !child;
            char itemId[48];
            std::snprintf(itemId, sizeof itemId, "##%s-%llu", header ? "siblings" : "member",
                          static_cast<unsigned long long>(m.ref.serial));
            if (ImGui::Selectable(itemId, header ? expanded_ == m.ref : member_ == m.ref,
                                  header ? ImGuiSelectableFlags_NoAutoClosePopups : ImGuiSelectableFlags_None)) {
                if (header)
                    expanded_ = expanded_ == m.ref ? SubjectRef{} : m.ref;
                else
                    member_ = m.ref;
            }
            ImGui::SameLine();
            if (header)
                ImGui::Text("%s %.*s   (%u siblings)", expanded_ == m.ref ? "-" : "+", int(m.name().size()),
                            m.name().data(), group.count);
            else
                ImGui::Text("%s%s   %.1f to %.1f s", child ? "    " : "", memberLabel(m).data(),
                            m.first.count() / 1000., m.last.count() / 1000.);
        }
    ImGui::EndCombo();
}
std::optional<Milliseconds> WorkloadTrackView::draw(const WorkloadHistory& work, TimeRange viewport,
                                                    TimeRange selection, Milliseconds cursor,
                                                    std::optional<Milliseconds>& hover, const PlotPalette& palette,
                                                    int peakLabels, int hoverContributors) {
    const auto tint = [](ImU32 c) { return ImGui::GetColorU32(c); };
    using namespace std::chrono_literals;
    if (!work.contains(lane_)) {
        ImGui::TextUnformatted("Selected workload has expired.");
        return {};
    }
    const auto& lane = work.metadata(lane_.slot);
    const bool process = lane.kind == SubjectKind::process;
    {
        ValueFont values;
        ImGui::TextWrapped("%s   /   observed %.1f to %.1f s", memberLabel(lane).data(), lane.first.count() / 1000.,
                           lane.last.count() / 1000.);
    }
    unsigned visited = tracks_.prepare(work, lane_, member_);
    chooseMember(work);
    visited += tracks_.prepare(work, lane_, member_);
    if (auto* trace = FrameWork::current)
        trace->workloadReadings += visited;
    if (member_.serial && !work.contains(member_)) {
        ImGui::TextUnformatted("Selected identity has expired.");
        return {};
    }
    if (member_.serial) {
        const auto& member = work.metadata(member_.slot);
        ValueFont values;
        char observed[80];
        std::snprintf(observed, sizeof observed, "Observed %.1f to %.1f s", member.first.count() / 1000.,
                      member.last.count() / 1000.);
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ImGui::CalcTextSize(observed).x <= right)
            ImGui::SameLine();
        ImGui::TextDisabled("%s", observed);
    }
    const char* ioLabel = process ? (member_.serial ? "Task I/O, all devices" : "Job root I/O, all devices")
                                  : (member_.serial ? "Cgroup residual I/O, selected disk" : "Unit I/O, selected disk");
    constexpr std::array first{WorkMetric::cpu, WorkMetric::reads, WorkMetric::resident};
    constexpr std::array names{"CPU", "Storage", "RAM"};
    const std::array sources{member_.serial ? "Selected member" : (process ? "Whole job" : "Whole unit"), ioLabel,
                             member_.serial ? "Task RSS" : "Observed task RSS sum"};
    const unsigned rows = process ? 3 : 2;
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), line = ImGui::GetTextLineHeight();
    const ChartReadouts readouts(width, 2);
    const auto rowHeight = [&](unsigned row) { return readouts.minimumHeight(row == 1 ? 2 : 1, 2.4f); };
    float trackHeight = rowHeight(0) + rowHeight(1);
    if (rows == 3)
        trackHeight += rowHeight(2);
    ImGui::InvisibleButton("Workload history", {width, trackHeight}, ImGuiButtonFlags_EnableNav);
    plotMin_ = ImGui::GetItemRectMin();
    plotMax_ = ImGui::GetItemRectMax();
    plotMin_.x += readouts.plotLeft();
    const float plotWidth = readouts.plotWidth();
    plotMax_.x = plotMin_.x + plotWidth;
    const bool hovered = ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect(plotMin_, plotMax_);
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    }
    const auto duration = (viewport.end - viewport.begin).count();
    auto xAt = [&](Milliseconds t) { return plotMin_.x + plotWidth * (t - viewport.begin).count() / duration; };
    const auto mouse = ImGui::GetIO().MousePos;
    if (hovered)
        hover = viewport.begin +
                Milliseconds{std::clamp<long>(static_cast<long>((mouse.x - plotMin_.x) * duration / plotWidth), 0,
                                              duration - 1)};
    const auto inspected = hover.value_or(cursor);
    const auto* at = tracks_.at(inspected);
    auto* draw = ImGui::GetWindowDrawList();
    float y = origin.y;
    for (unsigned row = 0; row < rows; ++row) {
        const auto m = first[row];
        const bool io = m == WorkMetric::reads;
        const auto unit = m == WorkMetric::cpu ? Unit::cores : (io ? Unit::bytesPerSecond : Unit::bytes);
        const float legendY = y + (readouts.wide() ? 0 : readouts.headingLines() * line);
        const float top = y + readouts.plotTop(io ? 2 : 1),
                    bottom = y + rowHeight(row) - (readouts.wide() ? line * .5f : 4);
        FrameWork::scan();
        double max = 0;
        for (auto part : tracks_.history().intervals())
            for (const auto& span : part)
                if (span.begin < viewport.end && span.end > viewport.begin) {
                    max = std::max(max, span[m].sum);
                    if (io)
                        max = std::max(max, span[WorkMetric::writes].sum);
                }
        const auto limit = std::exp2(std::ceil(std::log2(std::max(max, 1.))));
        const auto value = [&](WorkMetric metric) {
            const auto v = at ? (*at)[metric] : WorkValue{};
            return v.reported ? v.sum : noReading;
        };
        const auto reading = [&](WorkMetric metric) { return formatValue(value(metric), unit); };
        const auto summary = io ? value(m) + value(WorkMetric::writes) : value(m);
        readouts.heading({origin.x, y}, names[row], sources[row], formatValue(summary, unit), formatValue(limit, unit));
        readouts.entry({origin.x, legendY}, 0, io ? "Read" : (m == WorkMetric::cpu ? "Running" : "Resident"),
                       reading(m), tint(palette.primary));
        if (io)
            readouts.entry({origin.x, legendY}, 1, "Write", reading(WorkMetric::writes), tint(palette.secondary));
        if (readouts.wide())
            draw->AddLine({origin.x, y + rowHeight(row) - 1}, {origin.x + width, y + rowHeight(row) - 1},
                          tint(palette.divider));
        draw->PushClipRect({plotMin_.x, top}, {plotMax_.x, bottom}, true);
        drawChartGrid({plotMin_.x, top}, {plotMax_.x, bottom}, bottom, viewport, tint(palette.background),
                      tint(palette.grid));
        auto series = [&](WorkMetric metric, ImU32 color, bool fill) {
            TraceChartVertices trace(draw->VtxBuffer.Size);
            FrameWork::scan();
            for (auto part : tracks_.history().intervals())
                for (const auto& span : part) {
                    const auto& v = span[metric];
                    if (!v.reported || span.begin >= viewport.end || span.end <= viewport.begin)
                        continue;
                    const float l = xAt(span.begin), r = xAt(span.end);
                    const float valueY = bottom - 1 - static_cast<float>(v.sum / limit) * (bottom - top - 2);
                    if (fill)
                        draw->AddRectFilled({l, valueY}, {r, bottom},
                                            (color & 0xffffff) | (((color >> 24) / 4u) << 24));
                    draw->AddLine({l, valueY}, {r, valueY}, color, 1.5f);
                    if (v.reported < v.expected)
                        draw->AddLine({l, top + 1}, {r, top + 1}, tint(palette.pressure));
                }
        };
        series(m, tint(palette.primary), true);
        if (io)
            series(WorkMetric::writes, tint(palette.secondary), false);
        draw->AddRectFilled({xAt(selection.begin), top}, {xAt(selection.end), bottom}, tint(palette.selectionFill));
        draw->AddLine({xAt(cursor), top}, {xAt(cursor), bottom}, tint(palette.selectionEdge));
        if (peakLabels) {
            ChartPeaks primary, secondary;
            auto peaks = [&](WorkMetric metric, ChartPeaks& output) {
                FrameWork::scan();
                PeakFinder finder(viewport, output);
                for (auto part : tracks_.history().intervals())
                    for (const auto& frame : part) {
                        const auto& v = frame[metric];
                        finder.observe(frame.begin, frame.end, v.reported ? v.sum : noReading);
                    }
                finder.finish();
            };
            peaks(m, primary);
            if (io)
                peaks(WorkMetric::writes, secondary);
            const std::array labels{
                PeakSeries{primary, io ? "Read" : names[row], unit, limit, tint(palette.primary), top, bottom},
                PeakSeries{secondary, "Write", unit, limit, tint(palette.secondary), top, bottom}};
            drawPeakLabels(viewport, {plotMin_.x, top}, {plotMax_.x, bottom}, labels, peakLabels,
                           hover ? std::optional<float>(xAt(inspected)) : std::nullopt);
        }
        if (hover)
            draw->AddLine({xAt(inspected), top}, {xAt(inspected), bottom}, ImGui::GetColorU32(ImGuiCol_Text));
        draw->PopClipRect();
        if (hoverContributors && hovered && mouse.y >= top && mouse.y < bottom)
            drawContributorTooltip(
                &work, inspected,
                {io ? Resource::disk : (m == WorkMetric::cpu ? Resource::cpu : Resource::memory), lane_, member_},
                hoverRanking_, hoverContributors,
                at && ((*at)[m].reported || (io && (*at)[WorkMetric::writes].reported)));
        y += rowHeight(row);
    }
    {
        ValueFont values;
        ImGui::TextDisabled("%.1f to %.1f s   /   inspect %.3f s", viewport.begin.count() / 1000.,
                            viewport.end.count() / 1000., inspected.count() / 1000.);
        if (at && (*at)[WorkMetric::cpu].expected)
            ImGui::TextDisabled("CPU measured for %u of %u observed members.", (*at)[WorkMetric::cpu].reported,
                                (*at)[WorkMetric::cpu].expected);
    }
    ImGui::TextWrapped(
        "%s", process ? "Task I/O includes waited-for children. Shared pages can occur in multiple RSS readings."
                      : "Unit storage and CPU exclude separately attributed nested units. Unit RSS was not captured.");
    if (hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Middle) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return inspected;
    return {};
}
} // namespace procglass
