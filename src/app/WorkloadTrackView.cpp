#include "app/WorkloadTrackView.hpp"
#include "app/ChartReadouts.hpp"
#include "app/ContributorTooltip.hpp"
#include "app/FrameWork.hpp"
#include "app/PeakLabels.hpp"
#include "app/Typography.hpp"
#include "core/GraphLayout.hpp"
#include <cmath>
#include <cstdio>
#include <imgui_internal.h>

namespace procglass {
namespace {
constexpr std::array metrics{WorkMetric::cpu, WorkMetric::reads, WorkMetric::resident};
constexpr std::array names{"CPU", "Storage", "RAM"};
constexpr std::array units{Unit::cores, Unit::bytesPerSecond, Unit::bytes};
constexpr std::array resources{Resource::cpu, Resource::disk, Resource::memory};
double reading(const WorkSpan& sample, WorkMetric m) {
    return sample[m].reported ? sample[m].sum : noReading;
}
std::array<char, 112> inspectionLabel(TimeRange viewport, Milliseconds time) {
    std::array<char, 112> text{};
    std::snprintf(text.data(), text.size(), "%.1f to %.1f s   /   inspect %.3f s", viewport.begin.count() / 1000.,
                  viewport.end.count() / 1000., time.count() / 1000.);
    return text;
}
std::array<char, 96> coverageLabel(const WorkValue& cpu) {
    std::array<char, 96> text{};
    std::snprintf(text.data(), text.size(), "CPU measured for %u of %u observed members.", cpu.reported, cpu.expected);
    return text;
}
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

void paintWorkloadSeries(ImDrawList& draw, ChartPainter* painter, const IntervalRing<WorkSpan>& history,
                         PlotParts<WorkSpan> visible, WorkMetric metric, TimeRange range, WorkloadStyle style) {
    if (painter && painter->queueWorkload(history, visible, metric, range, style, draw))
        return;
    TraceChartVertices trace(draw.VtxBuffer.Size);
    FrameWork::scan();
    const auto xAt = [&](Milliseconds t) {
        return style.origin.x + style.width * (t - range.begin).count() / (range.end - range.begin).count();
    };
    for (auto part : visible.parts)
        for (const auto& span : part) {
            const auto& value = span[metric];
            if (!value.reported)
                continue;
            const float left = xAt(span.begin), right = xAt(span.end);
            const float y =
                style.bottom - 1 - static_cast<float>(value.sum / style.limit) * (style.bottom - style.origin.y - 2);
            if (style.fill)
                draw.AddRectFilled({left, y}, {right, style.bottom}, style.fill);
            draw.AddLine({left, y}, {right, y}, style.stroke, 1.5f);
            if (value.reported < value.expected)
                draw.AddLine({left, style.origin.y + 1}, {right, style.origin.y + 1}, style.partial);
        }
}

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
Milliseconds WorkloadTrackView::timeAt(TimeRange viewport, float x) const {
    const auto duration = (viewport.end - viewport.begin).count();
    return viewport.begin + Milliseconds{std::clamp<Milliseconds::rep>(
                                static_cast<Milliseconds::rep>((x - plotMin_.x) * duration / (plotMax_.x - plotMin_.x)),
                                0, duration - 1)};
}

std::optional<int> WorkloadTrackView::rowAt(ImVec2 point) const {
    if (!ImRect(hitBounds_).Contains(point))
        return {};
    for (unsigned i = 0; i < rowCount_; ++i) {
        const auto& row = rows_[i];
        if (ImRect(row.sourceHint).Contains(point))
            return {};
        if (point.y >= row.top && point.y < row.bottom)
            return static_cast<int>(i);
    }
    return -1;
}

ContributorScope WorkloadTrackView::scope(unsigned row) const {
    ContributorScope result{resources[row], lane_, member_};
    if (windows_ && result.resource == Resource::disk)
        result.io = IoScope::allDisks;
    if (showSwap_ && result.resource == Resource::memory) {
        result.includeSwap = true;
        result.memory = memoryMetric_;
    }
    return result;
}
bool WorkloadTrackView::hasReading(unsigned row) const {
    if (row == 2 && showSwap_ && memoryMetric_ == MemoryMetric::swap)
        return sample_[WorkMetric::swap].reported;
    return sample_[metrics[row]].reported || (row == 1 && sample_[WorkMetric::writes].reported);
}
bool WorkloadTrackView::coverageFits() const {
    return coverageLine_ == (sample_[WorkMetric::cpu].expected != 0);
}

bool WorkloadTrackView::refresh(TimeRange viewport, Milliseconds time, int peakLabels) {
    bool changed = false;
    if (time < sample_.begin || time >= sample_.end) {
        const auto* at = tracks_.at(time);
        changed = at || sample_.end > sample_.begin;
        sample_ = at ? *at : WorkSpan{};
    }
    if (preparedRange_.begin == viewport.begin && preparedRange_.end == viewport.end)
        return changed;
    preparedRange_ = viewport;
    plot_.prepare(tracks_.history(), viewport, peakLabels != 0, rowCount_ == 3);
    for (unsigned i = 0; i < rowCount_; ++i) {
        const auto peak = plot_.maximum(metrics[i]);
        const auto maximum = i == 1                ? std::max(peak, plot_.maximum(WorkMetric::writes))
                             : i == 2 && showSwap_ ? std::max(peak, plot_.maximum(WorkMetric::swap))
                                                   : peak;
        const auto limit = std::exp2(std::ceil(std::log2(std::max(maximum, 1.))));
        changed |= rows_[i].limit != limit;
        rows_[i].limit = limit;
    }
    return changed;
}

void WorkloadTrackView::drawNumbers(ImDrawList& draw) const {
    for (unsigned i = 0; i < rowCount_; ++i) {
        const auto& row = rows_[i];
        const auto value = reading(sample_, metrics[i]);
        const auto second = reading(sample_, i == 2 ? WorkMetric::swap : WorkMetric::writes);
        if (row.summary.font)
            row.summary.draw(draw, formatValue(i == 1 ? value + second : value, units[i]));
        row.maximum.draw(draw, formatValue(row.limit, units[i]));
        row.first.draw(draw, formatValue(value, units[i]));
        if (i == 1 || (i == 2 && showSwap_))
            row.second.draw(draw, formatValue(second, units[i]));
    }
    if (coverageLine_)
        draw.AddText(face_, line_, coveragePos_, muted_, coverageLabel(sample_[WorkMetric::cpu]).data());
}

void WorkloadTrackView::drawPlots(ImDrawList& draw, ChartPainter& painter, TimeRange viewport, TimeRange selection,
                                  Milliseconds cursor, std::optional<Milliseconds> hover, const PlotPalette& colors,
                                  int peakLabels, int contributorRow, std::optional<TimeRange> contributorRange,
                                  TextMotion motion) {
    const PlotParts visible{tracks_.history().intervals(viewport.begin, viewport.end)};
    for (unsigned i = 0; i < rowCount_; ++i)
        paintRow(draw, &painter, i, visible, viewport, selection, cursor, hover, colors, peakLabels, true,
                 static_cast<int>(i) == contributorRow ? contributorRange : std::nullopt, motion);
    OverlayBrush(draw, painter.overlay())
        .text(face_, line_, footer_, muted_, inspectionLabel(viewport, hover.value_or(cursor)).data());
}

void WorkloadTrackView::paintRow(ImDrawList& draw, ChartPainter* painter, unsigned index, PlotParts<WorkSpan> visible,
                                 TimeRange viewport, TimeRange selection, Milliseconds cursor,
                                 std::optional<Milliseconds> hover, const PlotPalette& colors, int peakLabels,
                                 bool retained, std::optional<TimeRange> contributorRange, TextMotion motion) {
    const auto& row = rows_[index];
    const auto m = metrics[index];
    const auto& ink = colors.series(resources[index]);
    const bool io = index == 1;
    const auto width = plotMax_.x - plotMin_.x;
    const float top = row.top, bottom = row.bottom;
    const auto xAt = [&](Milliseconds t) {
        return plotMin_.x + width * (t - viewport.begin).count() / (viewport.end - viewport.begin).count();
    };
    const auto tint = [](ImU32 c) { return ImGui::GetColorU32(c); };
    draw.PushClipRect({plotMin_.x, top}, {plotMax_.x, bottom}, true);
    auto* overlay = retained && painter ? painter->overlay() : nullptr;
    const OverlayBrush brush(draw, overlay);
    const GridStyle grid{{plotMin_.x, top}, {plotMax_.x, bottom}, bottom, tint(colors.background), tint(colors.grid)};
    if (!retained || !painter || !painter->queueGrid(GraphLayout::limit + index, draw, grid, viewport))
        drawChartGrid(draw, grid, viewport);
    const auto series = [&](WorkMetric metric, ImU32 color, bool fill) {
        const auto shade = fill ? (color & 0xffffff) | (((color >> 24) / 4u) << 24) : 0u;
        paintWorkloadSeries(draw, painter, tracks_.history(), visible, metric, viewport,
                            {{plotMin_.x, top}, width, bottom, row.limit, color, shade, tint(colors.pressure)});
    };
    series(m, tint(ink.primary), true);
    const bool swap = index == 2 && showSwap_;
    const auto secondary = swap ? WorkMetric::swap : WorkMetric::writes;
    const auto secondaryColor = tint(swap ? colors.series(Resource::disk).primary : ink.secondary);
    if (io || swap)
        series(secondary, secondaryColor, false);
    brush.box({xAt(selection.begin), top}, {xAt(selection.end), bottom}, tint(colors.selectionFill));
    brush.line({xAt(cursor), top}, {xAt(cursor), bottom}, tint(colors.selectionEdge));
    if (contributorRange)
        brush.box({xAt(contributorRange->begin), top}, {xAt(contributorRange->end), bottom},
                  tint(colors.contributorFill));
    if (peakLabels) {
        const std::array labels{PeakSeries{plot_.peaks(m),
                                           io     ? "Read"
                                           : swap ? "RSS"
                                                  : names[index],
                                           units[index], row.limit, tint(ink.primary), top, bottom},
                                PeakSeries{plot_.peaks(secondary), swap ? "Swap" : "Write", units[index], row.limit,
                                           secondaryColor, top, bottom}};
        peakLabels_[index].draw(draw, *face_, line_, viewport, {plotMin_.x, top}, {plotMax_.x, bottom},
                                std::span(labels).first(io || swap ? 2 : 1), {static_cast<unsigned>(peakLabels), 0},
                                hover ? std::optional<float>(xAt(*hover)) : std::nullopt, overlay, motion);
    }
    if (hover && !contributorRange)
        brush.line({xAt(*hover), top}, {xAt(*hover), bottom}, ImGui::GetColorU32(ImGuiCol_Text));
    draw.PopClipRect();
}

std::optional<Milliseconds> WorkloadTrackView::draw(const WorkloadHistory& work, TimeRange viewport,
                                                    TimeRange selection, Milliseconds cursor,
                                                    std::optional<Milliseconds>& hover, const PlotPalette& palette,
                                                    int peakLabels, int hoverContributors, ChartPainter* painter,
                                                    bool retain, bool showSwap, MemoryMetric memory,
                                                    TextMotion motion) {
    const auto tint = [](ImU32 c) { return ImGui::GetColorU32(c); };
    using namespace std::chrono_literals;
    resetLayout();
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
    const bool windows = work.hasWindowsProcesses();
    windows_ = windows;
    showSwap_ = process && !windows && showSwap;
    memoryMetric_ = memory;
    const char* ioLabel = windows ? "Process charges, all disks"
                          : process
                              ? (member_.serial ? "Task I/O, all devices" : "Job root I/O, all devices")
                              : (member_.serial ? "Cgroup residual I/O, selected disk" : "Unit I/O, selected disk");
    const std::array sources{member_.serial ? "Selected member" : (process ? "Whole job" : "Whole unit"), ioLabel,
                             windows     ? (member_.serial ? "Working set" : "Working set sum")
                             : showSwap_ ? (member_.serial ? "Selected member" : "Whole job")
                                         : (member_.serial ? "Task RSS" : "Observed task RSS sum")};
    rowCount_ = process ? 3 : 2;
    rows_ = {};
    preparedRange_ = {};
    sample_ = {};
    face_ = &valueTypeface();
    muted_ = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), line = ImGui::GetTextLineHeight();
    const ChartReadouts readouts(width, 2);
    const auto entries = [&](unsigned row) { return row == 1 || (row == 2 && showSwap_) ? 2 : 1; };
    const auto rowHeight = [&](unsigned row) { return readouts.minimumHeight(entries(row), 2.4f); };
    float trackHeight = rowHeight(0) + rowHeight(1);
    line_ = line;
    if (rowCount_ == 3)
        trackHeight += rowHeight(2);
    ImGui::InvisibleButton("Workload history", {width, trackHeight}, ImGuiButtonFlags_EnableNav);
    plotMin_ = ImGui::GetItemRectMin();
    plotMax_ = ImGui::GetItemRectMax();
    plotMin_.x += readouts.plotLeft();
    const float plotWidth = readouts.plotWidth();
    plotMax_.x = plotMin_.x + plotWidth;
    const bool hovered = ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect(plotMin_, plotMax_);
    if (hovered && (ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen ||
                    ImGui::GetCurrentContext()->NavHighlightItemUnderNav))
        retain = false;
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    }
    const auto mouse = ImGui::GetIO().MousePos;
    if (hovered)
        hover = timeAt(viewport, mouse.x);
    const auto inspected = hover.value_or(cursor);
    refresh(viewport, inspected, peakLabels);
    ImRect bounds{plotMin_, plotMax_};
    bounds.ClipWith(ImGui::GetCurrentWindow()->ClipRect);
    hitBounds_ = bounds.ToVec4();
    retained_ = retain;
    hovered_ = hovered;
    PlotParts<WorkSpan> visible{};
    if (!retain)
        visible.parts = tracks_.history().intervals(viewport.begin, viewport.end);
    auto* draw = ImGui::GetWindowDrawList();
    float y = origin.y;
    for (unsigned row = 0; row < rowCount_; ++row) {
        const auto m = metrics[row];
        const bool io = row == 1;
        const auto unit = units[row];
        const auto& ink = palette.series(resources[row]);
        auto& pane = rows_[row];
        const float legendY = y + (readouts.wide() ? 0 : readouts.headingLines() * line);
        pane.top = y + readouts.plotTop(entries(row));
        pane.bottom = y + rowHeight(row) - (readouts.wide() ? line * .5f : 4);
        const auto value = reading(sample_, m), second = reading(sample_, WorkMetric::writes);
        const auto label = [=](double n) { return retain ? Label{} : formatValue(n, unit); };
        pane.sourceHint =
            readouts.heading({origin.x, y}, names[row], sources[row], label(io ? value + second : value),
                             label(pane.limit), retain ? &pane.summary : nullptr, retain ? &pane.maximum : nullptr);
        readouts.entry({origin.x, legendY}, 0,
                       io ? "Read"
                          : (m == WorkMetric::cpu ? "Running"
                             : showSwap_          ? "RSS"
                                                  : "Resident"),
                       label(value), tint(ink.primary), true, retain ? &pane.first : nullptr);
        if (io)
            readouts.entry({origin.x, legendY}, 1, "Write", label(second), tint(ink.secondary), true,
                           retain ? &pane.second : nullptr);
        if (row == 2 && showSwap_)
            readouts.entry({origin.x, legendY}, 1, "Swap", label(reading(sample_, WorkMetric::swap)),
                           tint(palette.series(Resource::disk).primary), true, retain ? &pane.second : nullptr);
        if (readouts.wide())
            draw->AddLine({origin.x, y + rowHeight(row) - 1}, {origin.x + width, y + rowHeight(row) - 1},
                          tint(palette.divider));
        if (!retain) {
            const bool inspectContributors =
                hoverContributors && hovered && mouse.y >= pane.top && mouse.y < pane.bottom;
            const auto contributorScope = scope(row);
            const bool hasMeasurement = inspectContributors && hasReading(row);
            const auto observation =
                hoveredContributors(&work, contributorScope, inspected, viewport, hasMeasurement, hoverRanking_);
            paintRow(*draw, painter, row, visible, viewport, selection, cursor, hover, palette, peakLabels, false,
                     observation.highlight, motion);
            if (inspectContributors)
                drawContributorTooltip(&work, contributorScope, hoverRanking_, hoverContributors, hasMeasurement,
                                       nullptr, observation);
        }
        y += rowHeight(row);
    }
    {
        ValueFont values;
        coverageLine_ = sample_[WorkMetric::cpu].expected != 0;
        const auto textLine = [&](auto text, ImVec2& pos) {
            if (retain) {
                pos = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImGui::CalcTextSize(text.data()));
            } else
                ImGui::TextDisabled("%s", text.data());
        };
        textLine(inspectionLabel(viewport, inspected), footer_);
        if (coverageLine_)
            textLine(coverageLabel(sample_[WorkMetric::cpu]), coveragePos_);
    }
    ImGui::TextWrapped(
        "%s", windows ? "Shared pages can occur in multiple working sets."
              : process
                  ? "Task I/O includes waited-for children. Shared pages can occur in multiple RSS readings."
                  : "Unit storage and CPU exclude separately attributed nested units. Unit RSS was not captured.");
    if (showSwap_)
        ImGui::TextWrapped("Swap covers private anonymous pages. BPF readings are estimates.");
    if (hovered && !ImGui::IsMouseDown(ImGuiMouseButton_Middle) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        return inspected;
    return {};
}
} // namespace procglass
