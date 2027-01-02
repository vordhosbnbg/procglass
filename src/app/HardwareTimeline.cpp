#include "app/HardwareTimeline.hpp"
#include "app/ChartReadouts.hpp"
#include "app/ContributorTooltip.hpp"
#include "app/CpuStackView.hpp"
#include "app/FrameWork.hpp"
#include "app/GpuReadout.hpp"
#include "app/IconButton.hpp"
#include "app/PeakLabels.hpp"
#include "app/Staircase.hpp"
#include "app/Typography.hpp"
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdio>

namespace procglass {
using namespace std::chrono_literals;
namespace {
constexpr auto absent = Metric::count;
constexpr double temperatureLimit = 120;
struct Row {
    const char* name;
    const char* firstLabel;
    const char* secondLabel;
    Metric first, second, stall, temperature;
    Unit unit;
};
constexpr std::array<Row, 6> rows{
    {{"CPU", "Busy", "", Metric::cpu, absent, Metric::cpuStall, Metric::cpuTemperature, Unit::percent},
     {"RAM", "Used RAM", "Anon resident", Metric::usedRam, Metric::residentAnon, Metric::memoryStall, absent,
      Unit::bytes},
     {"Disk", "Read", "Write", Metric::diskRead, Metric::diskWrite, Metric::ioStall, Metric::diskTemperature,
      Unit::bytesPerSecond},
     {"Network", "Receive", "Transmit", Metric::receive, Metric::transmit, absent, absent, Unit::bytesPerSecond},
     {"GPU", "Busy", "", Metric::gpuBusy, absent, absent, Metric::gpuTemperature, Unit::percent},
     {"VRAM", "Used VRAM", "Capacity", Metric::vramUsed, Metric::vramTotal, absent, absent, Unit::bytes}}};

const Row& rowFor(GraphRow graph, std::size_t counterSlot) {
    static constexpr Row engines{"GPU", "Engine max", "", Metric::gpuBusy, absent, absent, absent, Unit::percent};
    static constexpr Row clock{"GPU", "Clock", "", Metric::gpuClock, absent, absent, absent, Unit::megahertz};
    static constexpr Row buffers{"GPU RAM", "Client sum", "", Metric::gpuResident, absent, absent, absent, Unit::bytes};
    if (graph.showsBuffers())
        return buffers;
    if (graph.showsActivity())
        return graph.monitor == GpuMonitor::clock ? clock : engines;
    static constexpr Row counters{"GPU",
                                  "Execution",
                                  "DRAM BW",
                                  Metric::gpuExecution,
                                  Metric::gpuBandwidth,
                                  absent,
                                  Metric::gpuTemperature,
                                  Unit::percent};
    if (graph.resource == Resource::gpu && graph.slot == counterSlot && counterSlot < GpuPercentages::capacity)
        return counters;
    return rows[static_cast<unsigned>(graph.resource)];
}

Unit legendUnit(GraphRow graph, const Row& row, unsigned index) {
    if (graph.showsActivity()) {
        constexpr std::array units{Unit::percent, Unit::megahertz, Unit::bytesPerSecond, Unit::watts};
        if (graph.monitor == GpuMonitor::clock)
            return index ? Unit::percent : Unit::megahertz;
        return units[index];
    }
    if (row.first == Metric::usedRam && index >= 3)
        return Unit::bytes;
    return index == 3 ? Unit::celsius : index == 2 ? Unit::percent : row.unit;
}

double axisLimit(const HardwarePlot& plot, const Row& row, GraphRow graph, const HardwareHistory& history, bool live) {
    if (graph.showsBuffers()) {
        const auto limit =
            std::fmax(plot.peak(row.first), live ? history.latestGpuResident(graph.slot).value : noReading);
        return std::isfinite(limit) ? std::exp2(std::ceil(std::log2(std::max(1., limit)))) : noReading;
    }
    if (row.first == Metric::gpuClock)
        return std::fmax(std::max(graph.maxClockMHz, 1u), plot.peak(row.first));
    if (row.unit == Unit::percent)
        return 1;
    if (row.first == Metric::vramUsed) {
        const auto limit = std::fmax(plot.peak(Metric::vramUsed), plot.peak(Metric::vramTotal));
        return std::isfinite(limit) ? std::max(1., limit) : noReading;
    }
    if (row.unit == Unit::bytes)
        return plot.peak(Metric::ramTotal);
    const auto peak = std::fmax(plot.peak(row.first), plot.peak(row.second));
    return std::isfinite(peak) ? std::exp2(std::ceil(std::log2(std::max(1.0, peak)))) : noReading;
}

std::array<PeakSeries, 4> peakSeries(const HardwarePlot& plot, const Row& row, double limit, const PlotPalette& colors,
                                     Resource resource, float plotTop, float plotEnd, float band, float swapHeight) {
    static constexpr ChartPeaks empty;
    const auto& series = colors.series(resource);
    const auto mainEnd = plotEnd - band - swapHeight;
    return std::array{
        PeakSeries{plot.recordedPeaks(row.first), row.firstLabel, row.unit, limit, series.primary, plotTop, mainEnd},
        PeakSeries{row.second == absent ? empty : plot.recordedPeaks(row.second), row.secondLabel, row.unit, limit,
                   series.secondary, plotTop, mainEnd, row.second == Metric::gpuBandwidth},
        PeakSeries{row.stall == absent ? empty : plot.recordedPeaks(row.stall), "Stall", Unit::percent, 1,
                   colors.pressure, plotEnd - band + 1, plotEnd},
        PeakSeries{row.temperature == absent ? empty : plot.recordedPeaks(row.temperature), "Temp", Unit::celsius,
                   temperatureLimit, colors.temperature, plotTop, plotEnd - band}};
}

void paintSeries(ImDrawList& draw, ChartPainter* painter, unsigned slot, HardwarePlot& plot, TimeRange range,
                 Metric metric, double limit, ImVec2 origin, float width, float height, ImU32 color, bool filled,
                 float opacity = 1.f, bool thin = false, bool follow = false) {
    TraceChartVertices trace(draw.VtxBuffer.Size);
    const auto rgb = color & ~IM_COL32_A_MASK;
    const auto stroke = rgb | (static_cast<ImU32>(255 * opacity) << IM_COL32_A_SHIFT);
    const auto fill = filled ? rgb | (static_cast<ImU32>(64 * opacity) << IM_COL32_A_SHIFT) : 0;
    const auto spans = plot.spans(metric, follow ? std::optional(range) : std::nullopt);
    if (painter && painter->queue(slot, plot.capturedSpans(metric), spans, range,
                                  {origin, {width, height}, limit, stroke, fill, thin}, draw))
        return;
    drawStaircase(draw, spans, range, origin, {width, height}, limit, stroke, fill, thin ? 1.f : 1.3f);
}
std::size_t ioSlot(GraphRow graph) {
    return graph.resource == Resource::disk || graph.resource == Resource::network ? graph.slot : primaryIoDevice;
}
std::array<double, 5> rowReadings(const HardwareHistory& history, const HardwareInterval* sample, Milliseconds time,
                                  GraphRow graph, const Row& row, bool live) {
    if (graph.showsActivity()) {
        const auto* entry = live ? history.liveActivity(graph.slot, time) : history.activityAt(graph.slot, time);
        if (!entry)
            return {noReading, noReading, noReading, noReading};
        const auto& a = entry->activity;
        if (graph.monitor == GpuMonitor::clock)
            return {a.clockMHz, a.sleep, noReading, noReading};
        return {a.value(Metric::gpuBusy), a.clockMHz, a.bytesPerSecond, a.watts};
    }
    const auto value = [&](Metric metric) {
        if (metric == absent)
            return noReading;
        if (metric == Metric::gpuResident) {
            const auto prior = history.latestGpuResident(graph.slot);
            if (time >= prior.time && time < prior.until)
                return static_cast<double>(prior.value);
            return history.valueAt(metric, time, graph.slot);
        }
        if (metric == Metric::gpuBusy && history.timedBusy(graph.slot))
            return live ? history.liveBusy(graph.slot, time) : history.valueAt(metric, time, graph.slot);
        if (isGpuCounter(metric))
            return live ? history.liveCounter(metric, graph.slot, time) : history.valueAt(metric, time, graph.slot);
        if (isTemperature(metric) && live)
            return history.latestTemperature(metric, graph.slot, ioSlot(graph));
        if (isTemperature(metric) || metric == Metric::vramUsed || metric == Metric::vramTotal ||
            ioSlot(graph) != primaryIoDevice)
            return history.valueAt(metric, time, graph.slot, ioSlot(graph));
        return sample ? sample->value(metric, graph.slot) : noReading;
    };
    if (row.first == Metric::usedRam)
        return {value(row.first), value(row.second), value(row.stall), value(Metric::swapUsed),
                value(Metric::swapTotal)};
    return {value(row.first), value(row.second), value(row.stall), value(row.temperature)};
}
std::uint64_t metricMask(const Row& row) {
    std::uint64_t mask = 1ull << static_cast<unsigned>(row.first);
    for (auto m : {row.second, row.stall, row.temperature})
        if (m != absent)
            mask |= 1ull << static_cast<unsigned>(m);
    if (row.first == Metric::usedRam)
        mask |=
            (1ull << static_cast<unsigned>(Metric::ramTotal)) | (1ull << static_cast<unsigned>(Metric::swapFraction));
    return mask;
}
PeakLabelCounts peakCounts(const DesktopPreferences& preferences) {
    return {static_cast<unsigned>(preferences.peakLabels), static_cast<unsigned>(preferences.temperaturePeakLabels)};
}
std::uint64_t peakMetricMask(const Row& row, PeakLabelCounts counts) {
    const auto thermal = row.temperature == absent ? 0u : (1ull << static_cast<unsigned>(row.temperature));
    const auto chart =
        counts.chart ? metricMask(row) & ~thermal & ~(1ull << static_cast<unsigned>(Metric::swapFraction)) : 0u;
    return chart | (counts.temperature ? thermal : 0u);
}
Milliseconds inspectedTime(TimeRange range, float fraction) {
    const auto duration = (range.end - range.begin).count();
    return range.begin + Milliseconds{std::min(duration - 1, static_cast<Milliseconds::rep>(fraction * duration))};
}
void drawPin(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const auto point = [=](float x, float y) { return ImVec2{center.x + x * size, center.y + y * size}; };
    const float stroke = std::max(1.2f, size * .075f);
    const ImVec2 head[]{point(-.19f, -.34f), point(.19f, -.34f), point(.15f, -.05f),
                        point(.28f, .09f),   point(-.28f, .09f), point(-.15f, -.05f)};
    draw->AddPolyline(head, 6, color, stroke, ImDrawFlags_Closed);
    draw->AddLine(point(0, .09f), point(0, .37f), color, stroke);
}
std::array<char, 96> inspectionText(Milliseconds time, bool observed, bool hovered) {
    std::array<char, 96> text{};
    if (time < 0ms)
        std::snprintf(text.data(), text.size(), "Before capture");
    else
        std::snprintf(text.data(), text.size(),
                      !observed ? "No observation at %.3f s"
                      : hovered ? "Inspect %.3f s"
                                : "Pinned %.3f s",
                      time.count() / 1000.);
    return text;
}
void writeGpuActivity(TooltipText& out, const GpuActivityInterval* entry, GpuMonitor monitor) {
    out.line(out.normal, "Intel GPU");
    out.technical = true;
    if (!visitGpuFields(entry, false, [&](const char* name, const Label& value) {
            out.line(out.normal, "%s  %s", name, value.data());
        }))
        out.line(out.muted, "No GPU observation at this time");
    else
        out.line(out.muted, "%.3f – %.3f s", entry->begin.count() / 1000., entry->end.count() / 1000.);
    if (monitor == GpuMonitor::clock)
        out.line(out.muted, "Engine counters unavailable");
}

bool hasChartReading(Resource resource, const std::array<double, 5>& readings, MemoryMetric memory) {
    if (resource == Resource::memory && memory == MemoryMetric::swap)
        return std::isfinite(readings[3]);
    return std::isfinite(readings[0]) ||
           ((resource == Resource::disk || resource == Resource::gpu) && std::isfinite(readings[1]));
}
ContributorScope contributorScope(GraphRow graph, const DeviceNames& devices, std::size_t counterSlot) {
    const bool namedDisk = graph.resource == Resource::disk &&
                           (graph.slot >= devices.disks.size() || devices.disks[graph.slot].name != devices.disk);
    return {.resource = graph.resource,
            .device = (usesGpuAdapter(graph.resource) || namedDisk || graph.resource == Resource::network)
                          ? graph.slot
                          : primaryIoDevice,
            .gpuCounters = graph.resource == Resource::gpu && rowFor(graph, counterSlot).first == Metric::gpuExecution,
            .gpuBuffers = graph.showsBuffers()};
}
const char* unavailableAttribution(Resource resource) {
    return resource == Resource::network ? "Per-interface process traffic unavailable" : nullptr;
}
} // namespace

void HardwareTimeline::drawRuler(ImDrawList& draw, TimeRange range, std::optional<Milliseconds> hover, bool observed,
                                 ChartOverlay* overlay) {
    const OverlayBrush brush(draw, overlay);
    const auto& first = motion_.rows.front();
    const float x = first.min.x, width = first.max.x - x;
    const float line = motion_.line, y = motion_.tickY;
    auto& face = *motion_.face;
    float right = first.max.x;
    if (hover || view_.selection()) {
        const auto text = inspectionText(hover.value_or(cursor_), observed, hover.has_value());
        const float left =
            std::max(0.f, motion_.rulerRight - std::ceil(face.CalcTextSizeA(line, FLT_MAX, 0, text.data()).x));
        brush.text(&face, line, {left, y}, ImGui::GetColorU32(ImGuiCol_Text), text.data());
        right = std::min(right, left - line);
    }
    const auto duration = range.end - range.begin;
    const auto grid = timeGridSpacing(duration);
    auto lastRight = x - line;
    for (auto tick = (range.begin / grid) * grid; tick < range.end; tick += grid) {
        auto& label = tickLabels_[static_cast<std::size_t>(tick / grid) % tickLabels_.size()];
        if (label.face != &face || label.em != line || label.density != face.CurrentRasterizerDensity ||
            label.time != tick) {
            label.face = &face;
            label.em = line;
            label.density = face.CurrentRasterizerDensity;
            label.time = tick;
            std::snprintf(label.text.data(), label.text.size(), "%.1f s", tick.count() / 1000.);
            label.width = std::trunc(face.CalcTextSizeA(line, FLT_MAX, 0, label.text.data()).x + .99999f);
        }
        const float w = label.width;
        const auto left = x + width * (tick - range.begin).count() / duration.count() - w / 2;
        if (left >= x && left + w <= right && left >= lastRight + line) {
            brush.text(&face, line, {left, y}, motion_.muted, label.text.data(), labelMotion());
            lastRight = left + w;
        }
    }
}

void HardwareTimeline::paintPlot(ImDrawList& draw, unsigned i, const PlotRow& pane, TimeRange range,
                                 ChartPainter* painter, std::optional<TimeRange> paintedSelection,
                                 std::optional<Milliseconds> hover, const CpuStackHistory* stacks, float stackOpacity,
                                 bool retained, std::optional<TimeRange> contributorRange) {
    const auto& row = rowFor(pane.graph, counterSlot_);
    const float plotX = pane.min.x, plotTop = pane.min.y, plotEnd = pane.max.y, plotWidth = pane.max.x - plotX;
    const auto band = pane.band;
    const auto limit = pane.axis;
    const auto xAt = [&](Milliseconds t) {
        return plotX + plotWidth * (t - range.begin).count() / (range.end - range.begin).count();
    };
    const auto& colors = appearance_.palette();
    const auto& series = colors.series(pane.graph.resource);
    auto& plot = plots_[i];
    auto* overlay = retained && painter ? painter->overlay() : nullptr;
    const OverlayBrush brush(draw, overlay);
    const auto mainEnd = plotEnd - band - pane.swapHeight;
    const GridStyle grid{pane.min, pane.max, mainEnd, colors.background, colors.grid};
    if (!retained || !painter || !painter->queueGrid(i, draw, grid, range))
        drawChartGrid(draw, grid, range);
    const bool cpu = row.first == Metric::cpu;
    if (!cpu || stackOpacity < 1)
        paintSeries(draw, painter, i * 4, plot, range, row.first, limit, {plotX, plotTop}, plotWidth, mainEnd - plotTop,
                    series.primary, true, cpu ? 1 - stackOpacity : 1, false,
                    pane.graph.showsBuffers() && view_.following());
    if (cpu && stackOpacity > 0 && stacks)
        drawCpuStack(draw, painter, stackPlot_, *stacks, range, {plotX, plotTop}, {plotWidth, plotEnd - band - plotTop},
                     colors, stackOpacity);
    if (row.second != absent)
        paintSeries(draw, painter, i * 4 + 1, plot, range, row.second, limit, {plotX, plotTop}, plotWidth,
                    mainEnd - plotTop, series.secondary, false);
    if (row.temperature != absent)
        paintSeries(draw, painter, i * 4 + 3, plot, range, row.temperature, temperatureLimit, {plotX, plotTop},
                    plotWidth, plotEnd - band - plotTop, colors.temperature, false, .58f, true, view_.following());
    if (pane.swapHeight > 0) {
        brush.line({plotX, mainEnd}, {plotX + plotWidth, mainEnd}, colors.divider);
        paintSeries(draw, painter, i * 4 + 3, plot, range, Metric::swapFraction, 1, {plotX, mainEnd + 1}, plotWidth,
                    pane.swapHeight - 1, colors.series(Resource::disk).primary, true);
    }
    if (band) {
        brush.line({plotX, plotEnd - band}, {plotX + plotWidth, plotEnd - band}, colors.divider);
        paintSeries(draw, painter, i * 4 + 2, plot, range, row.stall, 1, {plotX, plotEnd - band + 1}, plotWidth,
                    band - 1, colors.pressure, true);
    }
    draw.PushClipRect({plotX, plotTop}, {plotX + plotWidth, plotEnd}, true);
    if (paintedSelection) {
        brush.box({xAt(paintedSelection->begin), plotTop}, {xAt(paintedSelection->end), plotEnd}, colors.selectionFill);
        brush.line({xAt(paintedSelection->begin), plotTop}, {xAt(paintedSelection->begin), plotEnd},
                   colors.selectionEdge);
    }
    if (contributorRange)
        brush.box({xAt(contributorRange->begin), plotTop}, {xAt(contributorRange->end), plotEnd},
                  colors.contributorFill);
    const auto counts = peakCounts(settings_.preferences);
    if (counts.chart || (counts.temperature && row.temperature != absent)) {
        const auto peaks =
            peakSeries(plot, row, limit, colors, pane.graph.resource, plotTop, plotEnd, band, pane.swapHeight);
        peakLabels_[i].draw(draw, *motion_.face, motion_.line, range, {plotX, plotTop}, {plotX + plotWidth, plotEnd},
                            peaks, counts, hover ? std::optional<float>(xAt(*hover)) : std::nullopt, overlay,
                            labelMotion());
    }
    if (hover && !contributorRange)
        brush.line({xAt(*hover), plotTop}, {xAt(*hover), plotEnd}, ImGui::GetColorU32(ImGuiCol_Text));
    draw.PopClipRect();
}

void HardwareTimeline::drawNumbers(ChartLayer& layer) {
    layer.begin(layer.numbers);
    for (const auto& pane : std::span(motion_.rows).first(motion_.count)) {
        const auto& row = rowFor(pane.graph, counterSlot_);
        const auto summary = row.unit == Unit::bytesPerSecond ? pane.readings[0] + pane.readings[1] : pane.readings[0];
        if (pane.summary.font)
            pane.summary.draw(layer.numbers, formatValue(summary, row.unit));
        pane.maximum.draw(layer.numbers, formatValue(pane.axis, row.unit));
        for (unsigned i = 0; i < pane.legends.size(); ++i)
            if (pane.legends[i].font)
                pane.legends[i].draw(layer.numbers, formatValue(pane.readings[i], legendUnit(pane.graph, row, i)));
    }
    if (contributors_.tracks().retained())
        contributors_.tracks().drawNumbers(layer.numbers);
    layer.end(layer.numbers);
}

bool HardwareTimeline::updateTooltip(ChartLayer& layer, TimeRange range, const HardwareHistory& history,
                                     const DeviceNames& devices, const WorkloadHistory* workloads,
                                     const CpuStackHistory* stacks, Milliseconds time, bool fullFrame) {
    auto& hover = *motion_.hover;
    hover.contributorRange.reset();
    const auto count = settings_.preferences.hoverContributors;
    const auto hide = [&] {
        layer.tooltip = nullptr;
        hover.direction = ImGuiDir_None;
        return true;
    };
    if (hover.row < 0)
        return hide();
    const auto& tracks = contributors_.tracks();
    const auto* pane = tracks.hovered() ? nullptr : &motion_.rows[hover.row];
    const auto bottom = pane ? pane->max.y - pane->band : 0.f;
    const bool cores = pane && motion_.stacked && pane->graph.resource == Resource::cpu && hover.pointer.y < bottom &&
                       bottom - pane->min.y > 1;
    const bool activity = pane && pane->graph.showsActivity();
    if (!cores && !count && !activity)
        return hide();
    TooltipInput input{};
    input.scope = pane ? contributorScope(pane->graph, devices, counterSlot_) : tracks.scope(hover.row);
    if (pane)
        pane->setMemoryScope(input.scope, hover.pointer.y);
    const auto* entry = activity ? history.activityAt(input.scope.device, time) : nullptr;
    if (entry)
        input.activityEnd = entry->end;
    input.workloads = count && !activity ? workloads : nullptr;
    input.reading = count && (pane ? hasChartReading(pane->graph.resource, pane->readings, input.scope.memory)
                                   : tracks.hasReading(hover.row));
    const auto observation =
        hoveredContributors(input.workloads, input.scope, time, range, input.reading, hoverRanking_);
    hover.contributorRange = observation.highlight;
    if (observation.device || observation.scan || observation.network) {
        input.scan = observation.network  ? observation.network->id
                     : observation.device ? observation.device->id
                                          : observation.scan->id;
        input.publication = workloads->publicationId();
    } else if (input.workloads && input.reading &&
               workloads->hasClientObservations(input.scope.resource, input.scope.device)) {
        input.publication = workloads->publicationId();
    }
    const auto* span = cores ? stackPlot_.at(time) : nullptr;
    if (cores) {
        input.stackSource = stacks->identity();
        input.coreTime = span ? span->peak.begin : time;
        if (span) {
            input.coreSample = span->peak.serial;
            if (hover.tooltip && hover.tooltip->stackSource == input.stackSource &&
                hover.tooltip->coreSample == input.coreSample && hover.coreY == hover.pointer.y)
                input.core = hover.tooltip->core;
            else
                input.core = coreAt(*span, *stacks, bottom - pane->min.y, bottom - hover.pointer.y);
            hover.coreY = hover.pointer.y;
        }
    }
    const auto write = [&](TooltipText& out) {
        if (cores)
            writeCpuStack(out, span, *stacks, input.core, appearance_.palette(), 1.f, time);
        if (activity)
            writeGpuActivity(out, entry, pane->graph.monitor);
        else if (count)
            writeContributors(out, workloads, input.scope, hoverRanking_, count, input.reading,
                              unavailableAttribution(input.scope.resource), observation, &cycleRanking_);
    };
    const auto previousSize = hover.size;
    if (hover.tooltip != input) {
        if (!fullFrame && hover.nativeTooltip)
            return false; // Reflow the clipped ImGui window when its inspection text changes.
        TooltipText out(layer.inspection, *motion_.body, *motion_.face, motion_.line);
        write(out);
        hover.size = out.finish();
        hover.tooltip = input;
        ++layer.tooltipRevision;
    } else if (layer.tooltip && hover.placedAt.x == hover.pointer.x && hover.placedAt.y == hover.pointer.y) {
        return true;
    }
    const auto* viewport = ImGui::GetMainViewport();
    const auto& style = ImGui::GetStyle();
    const auto padding = style.DisplaySafeAreaPadding;
    if (hover.size.x > viewport->WorkSize.x - 2 * padding.x || hover.size.y > viewport->WorkSize.y - 2 * padding.y) {
        layer.tooltip = nullptr;
        if (fullFrame && ImGui::BeginTooltip()) {
            TooltipText out;
            write(out);
            ImGui::EndTooltip();
            hover.nativeTooltip = true;
        }
        return hover.nativeTooltip;
    }
    ImRect extent{viewport->Pos, {viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y}};
    extent.Expand({-padding.x, -padding.y});
    const auto scale = style.MouseCursorScale;
    const ImVec2 ref{hover.pointer.x + 1.f, hover.pointer.y};
    const ImRect avoid{ref.x - 16.f, ref.y - 8.f, ref.x + 24.f * scale, ref.y + 24.f * scale};
    const auto place = [&](ImVec2 size) {
        return ImGui::FindBestWindowPosForPopupEx({ref.x + 16.f * scale, ref.y + 10.f * scale}, size, &hover.direction,
                                                  extent, avoid, ImGuiPopupPositionPolicy_Tooltip);
    };
    // ImGui first places an auto-fitting window using its previous content size and keeps that side if it still fits.
    if (hover.direction != ImGuiDir_None && (previousSize.x != hover.size.x || previousSize.y != hover.size.y))
        place(previousSize);
    layer.tooltipOffset = ImTrunc(place(hover.size));
    hover.placedAt = hover.pointer;
    layer.tooltip = &layer.inspection;
    return true;
}

void HardwareTimeline::drawLayer(TimeRange range, ChartPainter& painter, ChartLayer& layer,
                                 std::optional<Milliseconds> hover, bool observed, const CpuStackHistory* stacks) {
    layer.begin(layer.plots);
    const auto selection = view_.selection();
    auto& tracks = contributors_.tracks();
    const auto* pointed = hover && motion_.hover ? &*motion_.hover : nullptr;
    const auto pointedRange = pointed ? pointed->contributorRange : std::nullopt;
    const int pointedRow = pointed ? pointed->row : -1;
    for (unsigned i = 0; i < motion_.count; ++i)
        paintPlot(layer.plots, i, motion_.rows[i], range, &painter, selection, hover, stacks,
                  motion_.stacked ? 1.f : 0.f, true,
                  !tracks.hovered() && static_cast<int>(i) == pointedRow ? pointedRange : std::nullopt);
    drawRuler(layer.plots, range, tracks.hovered() ? std::nullopt : hover, observed, painter.overlay());
    if (tracks.retained() && selection)
        tracks.drawPlots(layer.plots, painter, range, *selection, cursor_, hover, appearance_.palette(),
                         settings_.preferences.peakLabels, tracks.hovered() ? pointedRow : -1, pointedRange,
                         labelMotion());
    layer.end(layer.plots);
}

void HardwareTimeline::panGrab(float x, Milliseconds latest, Milliseconds oldest) {
    if (grab_->lastX == x)
        return;
    const auto span = grab_->range.end - grab_->range.begin;
    const auto shift = Milliseconds{std::lround((double(x) - grab_->startX) * span.count() / grab_->width)};
    view_.setDuration(span);
    view_.panFrom(grab_->range.end, -shift, latest, oldest);
    grab_->lastX = x;
}

Milliseconds HardwareTimeline::timeToObservationEdge(const HardwareHistory& history, TimeRange range) const {
    // All candidate peaks, span changes and readings occur at the input ring's actual boundaries.
    // Keep an open interval at both ends so exact-boundary inclusion always takes the ordinary path.
    auto travel = Milliseconds::max();
    const auto include = [&](const auto& ring) {
        const PlotParts all{ring.intervals()};
        if (all.empty())
            return;
        for (auto t : {range.begin, range.end}) {
            if (t < all[0].begin)
                travel = std::min(travel, all[0].begin - t);
            else if (t <= all[all.size() - 1].end) {
                const auto* at = ring.at(t);
                travel = std::min(travel, at && t > at->begin ? at->end - t : 0ms);
            }
        }
    };
    include(history);
    for (const auto& pane : std::span(motion_.rows).first(motion_.count)) {
        const auto graph = pane.graph;
        const auto& row = rowFor(graph, counterSlot_);
        const auto includeDevice = [&](const auto& ring) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(ring)>, IntervalRing<HardwareInterval>>)
                include(ring);
        };
        history.forMetric(row.first, graph.slot, includeDevice, ioSlot(graph));
        if (row.temperature != absent)
            history.forMetric(row.temperature, graph.slot, includeDevice, ioSlot(graph));
    }
    return travel;
}

bool HardwareTimeline::drawMotion(const HardwareHistory& history, Milliseconds captured, double now,
                                  ChartPainter& painter, ChartLayer& layer, const WorkloadHistory* workloads,
                                  const CpuStackHistory* stacks, std::optional<ImVec2> pointer,
                                  const DeviceNames* publishedDevices, bool samePublication, ScrollDamage* damage) {
    if (counterSlot_ != history.activeCounterSlot() || !motion_.count || (motion_.stacked && !stacks) ||
        (publishedDevices && *publishedDevices != layoutDevices_))
        return false;
    const auto selection = view_.selection();
    // A summary or ranked list describes the selection. Refresh it if its observations or catalog changed.
    if (selection && publishedDevices &&
        (!pinnedRows_ || pinInputs(history, captured, stacks, workloads) != pinnedInputs_))
        return false;
    auto& tracks = contributors_.tracks();
    auto& hoverLayout = motion_.hover;
    if (pointer) {
        // ImGui places native hints and owns the transition to the next widget.
        const auto& context = *ImGui::GetCurrentContext();
        if (!context.OpenPopupStack.empty() || context.TooltipPreviousWindow || !hoverLayout ||
            !ImRect(hoverLayout->hitMin, hoverLayout->hitMax).Contains(*pointer) ||
            ImGui::GetCurrentContext()->NavHighlightItemUnderNav ||
            (ImGui::GetIO().MouseDown[ImGuiMouseButton_Middle] && !grab_))
            return false;
        hoverLayout->pointer = *pointer;
        if (tracks.hovered()) {
            const auto row = tracks.rowAt(*pointer);
            if (!row)
                return false;
            hoverLayout->row = *row;
        } else {
            const auto& first = motion_.rows.front();
            hoverLayout->fraction = (pointer->x - first.min.x) / (first.max.x - first.min.x);
            hoverLayout->row = -1;
            for (unsigned i = 0; i < motion_.count; ++i) {
                const auto& pane = motion_.rows[i];
                if (ImRect(pane.sourceHint).Contains(*pointer))
                    return false; // ImGui owns the tooltip for a truncated device name.
                if (pointer->y >= pane.min.y && pointer->y < pane.max.y) {
                    hoverLayout->row = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    const auto end =
        liveEdge_.advance(captured, settings_.samplingInterval().duration(), now, appearance_.animateTransitions);
    const auto oldest = std::max(0ms, captured - 5min);
    view_.advanceZoom(end, oldest, now, appearance_.animateTransitions);
    if (pointer && grab_) {
        const auto following = view_.targetingLive();
        panGrab(pointer->x, end, oldest);
        if (following != view_.targetingLive())
            return false; // Repaint the title bar's Follow live state.
    }
    const auto range = view_.visibleRange(end, oldest);
    std::optional<Milliseconds> hover;
    if (hoverLayout)
        hover = tracks.hovered() ? tracks.timeAt(range, hoverLayout->pointer.x)
                                 : inspectedTime(range, hoverLayout->fraction);
    if (motion_.stacked)
        stackPlot_.prepare(*stacks, range, motion_.pixels, view_.zooming());
    const auto* texture = ImGui::GetIO().Fonts->TexData;
    const auto time = hover.value_or(selection ? cursor_ : range.end - 1ms);
    const auto* sample = history.at(time);
    bool numbersChanged = tracks.retained() && tracks.refresh(range, time, settings_.preferences.peakLabels);
    if (tracks.retained() && !tracks.coverageFits())
        return false; // Adding or removing the coverage line changes the scrollable window height.
    const bool liveOverview =
        view_.following() && !view_.zooming() && !hover && !selection && !motion_.stacked && !tracks.retained();
    const bool reuse =
        liveOverview && samePublication && liveObservations_ && liveObservations_->contains(range, captured);
    if (!reuse) {
        const auto same = [](double a, double b) { return a == b || (std::isnan(a) && std::isnan(b)); };
        for (unsigned i = 0; i < motion_.count; ++i) {
            auto& pane = motion_.rows[i];
            const auto& row = rowFor(pane.graph, counterSlot_);
            auto& plot = plots_[i];
            plot.prepare(history, range, motion_.pixels, pane.graph.slot, ioSlot(pane.graph), metricMask(row),
                         peakMetricMask(row, peakCounts(settings_.preferences)),
                         view_.following() ? ChartCapture::following : ChartCapture::pinned);
            if (row.first == Metric::usedRam && (pane.swapHeight > 0) != std::isfinite(plot.peak(Metric::swapFraction)))
                return false; // The swap band changes the legend and the graph bounds.
            const auto axis = axisLimit(plot, row, pane.graph, history, view_.following());
            const auto readings =
                rowReadings(history, sample, time, pane.graph, row, view_.following() && !hover && !selection);
            if (!same(axis, pane.axis) || !std::ranges::equal(pane.readings, readings, same)) {
                numbersChanged = true;
                pane.axis = axis;
                pane.readings = readings;
            }
        }
        liveObservations_.reset();
        if (liveOverview)
            liveObservations_ = LiveObservations{range, captured, timeToObservationEdge(history, range)};
    } else if (auto* work = FrameWork::current) {
        work->rowReuses += motion_.count;
    }
    if (hover && !updateTooltip(layer, range, history, layoutDevices_, workloads, stacks, *hover, false))
        return false;
    if (numbersChanged)
        drawNumbers(layer);
    const bool captionObserved = tracks.hovered() ? history.at(cursor_) != nullptr : sample != nullptr;
    painter.reuseHardwareRange(reuse ? std::optional(displayedRange_) : std::nullopt);
    drawLayer(range, painter, layer, hover, captionObserved, stacks);
    // ImGui publishes newly allocated atlas textures at EndFrame. A new glyph can grow the
    // atlas while shaping an updated reading. Rebuild the window against that atlas before submission.
    if (texture != ImGui::GetIO().Fonts->TexData)
        return false;
    const bool moved = range.begin != displayedRange_.begin || range.end != displayedRange_.end;
    layer.scrollBounds = {};
    const bool scroll = liveOverview && !layer.tooltip && !editing_ && !grab_ && !settings_.open() &&
                        !settings_.moving() && !appearance_.moving() && !inspectorOpacity_.moving() &&
                        !reservedLines_.moving() && !stackMix_.moving();
    if (scroll) {
        // All rows share a time axis. Without inspection the ruler only paints ticks
        // within that axis. Leave room for stroke fringes and glyph overhang.
        const auto& first = motion_.rows.front();
        const auto* viewport = ImGui::GetMainViewport();
        const float pad = std::max(4.f, motion_.line);
        layer.scrollBounds = {first.min.x - pad, first.min.y - pad, first.max.x + pad,
                              viewport->Pos.y + viewport->Size.y};
    }
    if (damage && moved && reuse && !numbersChanged && scroll) {
        // Cover old and new plot positions, including stroke overhang.
        constexpr float guard = 4;
        for (const auto& pane : std::span(motion_.rows).first(motion_.count))
            damage->bounds[damage->count++] = {pane.min.x - guard, pane.min.y - guard, pane.max.x + guard,
                                               pane.max.y + guard};
        const auto* viewport = ImGui::GetMainViewport();
        damage->bounds[damage->count++] = {viewport->Pos.x, motion_.tickY - guard, viewport->Pos.x + viewport->Size.x,
                                           motion_.tickY + motion_.line + guard};
    }
    displayedRange_ = range;
    if (view_.following() || animating()) {
        pinnedRows_ = 0;
    } else if (!pinnedRows_ || moved || publishedDevices) {
        // A future publication must compare with the viewport that actually reached the screen.
        pinnedRows_ = motion_.count;
        pinnedInputs_ = pinInputs(history, captured, stacks, workloads);
    }
    return true;
}

HardwareTimeline::PinInputs HardwareTimeline::pinInputs(const HardwareHistory& history, Milliseconds captured,
                                                        const CpuStackHistory* stacks,
                                                        const WorkloadHistory* workloads) const {
    PinInputs inputs;
    inputs.workloads = workloads;
    if (!pinShowsWorkloads_)
        workloads = nullptr;
    auto bounds = displayedRange_;
    if (const auto selection = view_.selection()) {
        const auto duration = selection->end - selection->begin;
        const auto oldest = std::max(0ms, captured - 5min);
        inputs.selectionExpired =
            oldest > 0ms && (duration == 0ms ? selection->end < oldest : selection->end <= oldest);
        bounds.begin = std::min(bounds.begin, selection->begin - (inspector_.comparing() ? duration : 0ms));
        // The cursor can sit on the right endpoint of an interval selection.
        bounds.end = std::max(bounds.end, selection->end + 1ms);
        if (workloads && duration == 0ms)
            for (const auto kind : {SubjectKind::process, SubjectKind::cgroup})
                if (const auto* frame = workloads->at(selection->begin, kind)) {
                    bounds.begin = std::min(bounds.begin, frame->begin);
                    bounds.end = std::max(bounds.end, frame->end);
                }
    }
    inputs.workFrame = workloads ? workloads->publicationId() : 0;
    // Records are immutable between append and eviction except for clipping the first begin.
    // These keys detect changes throughout the queried slice, including wrap and source replacement.
    const auto slice = [&](const auto& ring) {
        Slice key{&ring, ring.identity()};
        const PlotParts parts{ring.intervals(bounds.begin, bounds.end)};
        if (!parts.empty()) {
            const auto& first = parts[0];
            if constexpr (requires { first.serial; })
                key.first = first.serial;
            else
                key.first = ring.serialOf(first);
            key.last = key.first + parts.size() - 1;
            key.begin = first.begin;
        }
        return key;
    };
    inputs.hardware = slice(history);
    for (unsigned i = 0; i < pinnedRows_; ++i) {
        const auto graph = motion_.rows[i].graph;
        const auto temperature = rows[static_cast<unsigned>(graph.resource)].temperature;
        if (temperature != absent)
            history.forMetric(
                temperature, graph.slot, [&](const auto& ring) { inputs.temperatures[i] = slice(ring); },
                ioSlot(graph));
        if (graph.resource == Resource::cpu && settings_.stackCpuByCore() && stacks)
            inputs.stacks = slice(*stacks);
        // The inspector shows timestamped busy alongside device counters.
        // Either stream can arrive after the ordinary hardware publication.
        if (graph.resource == Resource::gpu && history.timedBusy(graph.slot))
            history.forMetric(Metric::gpuBusy, graph.slot,
                              [&](const auto& ring) { inputs.busy[graph.slot] = slice(ring); });
        if (graph.showsActivity() || (graph.resource == Resource::gpu && history.usingGpuCounters(graph.slot)) ||
            graph.resource == Resource::vram || graph.resource == Resource::disk ||
            graph.resource == Resource::network) {
            history.forMetric(
                rowFor(graph, counterSlot_).first, graph.slot,
                [&](const auto& ring) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(ring)>, IntervalRing<HardwareInterval>>)
                        inputs.devices[i] = inputs.hardware;
                    else
                        inputs.devices[i] = slice(ring);
                },
                ioSlot(graph));
        }
    }
    return inputs;
}

bool HardwareTimeline::pinUnchanged(const HardwareHistory& history, Milliseconds captured, const DeviceNames& devices,
                                    const WorkloadHistory* workloads, const CpuStackHistory* stacks) {
    if (!pinnedRows_ || devices != layoutDevices_ || counterSlot_ != history.activeCounterSlot())
        return false;
    const auto range = view_.visibleRange(captured, std::max(0ms, captured - 5min));
    if (range.begin != displayedRange_.begin || range.end != displayedRange_.end ||
        pinInputs(history, captured, stacks, workloads) != pinnedInputs_)
        return false;
    // A later reading outside the pin can settle a plateau whose summit is still on screen.
    const auto counts = peakCounts(settings_.preferences);
    if (counts.chart || counts.temperature) {
        for (unsigned i = 0; i < pinnedRows_; ++i) {
            const auto& pane = motion_.rows[i];
            const auto& row = rowFor(pane.graph, counterSlot_);
            auto& plot = plots_[i];
            const auto ranked = [&] {
                return rankPeakLabels(peakSeries(plot, row, pane.axis, appearance_.palette(), pane.graph.resource,
                                                 pane.min.y, pane.max.y, pane.band, pane.swapHeight),
                                      counts);
            };
            const auto before = ranked();
            plot.refreshPinnedPeaks(history, range, pane.graph.slot, ioSlot(pane.graph));
            const auto after = ranked();
            if (!std::ranges::equal(before.entries(), after.entries())) {
                pinnedRows_ = 0;
                return false;
            }
        }
    }
    return true;
}

HardwareTimeline::InspectorState HardwareTimeline::inspectorState() const {
    return {inspection_,
            focus_,
            bool(view_.selection()),
            contributors_.detailOpen(),
            contributors_.expanded(),
            workloadInspector_.groups(),
            inspector_.comparing(),
            contributors_.selectedLane(),
            contributors_.selectedMember(),
            contributors_.expandedMember(),
            workloadInspector_.selected()};
}
WindowAction HardwareTimeline::draw(const HardwareHistory& history, Milliseconds captured, const DeviceNames& devices,
                                    const WorkloadHistory* workloads, double now, const CpuStackHistory* stacks,
                                    WindowState window, ChartPainter* painter, ChartLayer* layer,
                                    WorkloadCaptureStatus capture) {
    counterSlot_ = history.activeCounterSlot();
    settings_.nvidiaActive = counterSlot_ < GpuPercentages::capacity;
    liveObservations_.reset();
    const auto& context = *ImGui::GetCurrentContext();
    const auto topPopup = [&] {
        return context.OpenPopupStack.empty() ? ImGuiID{} : context.OpenPopupStack.back().PopupId;
    };
    const ImGuiID initialPopup = topPopup();
    const auto popupChanging = [&] {
        if (topPopup() != initialPopup)
            return true;
        if (context.OpenPopupStack.empty())
            return false;
        const auto& top = context.OpenPopupStack.back();
        return !top.Window || top.Window->Appearing || top.OpenFrameCount >= context.FrameCount - 1;
    };
    const auto previousDirection = motion_.hover ? motion_.hover->direction : ImGuiDir_None;
    const auto previousSize = motion_.hover ? motion_.hover->size : ImVec2{};
    motion_.count = pinnedRows_ = 0;
    motion_.hover.reset();
    auto& tracks = contributors_.tracks();
    tracks.resetLayout();
    const auto initialMode = appearance_.animateTransitions;
    const auto initialInspector = inspectorState();
    const bool settingsWasOpen = settings_.open();
    const bool following = view_.targetingLive();
    editor_.advance(editing_, now, appearance_.animateTransitions);
    const auto input =
        titleBar_.draw(window, appearance_, now, following, editing_, editor_.controls(), settings_, capture);
    layoutChanged_ = input.toggleEdit || input.toggleFollow || settings_.needsFocus() ||
                     initialMode != appearance_.animateTransitions ||
                     (!appearance_.animateTransitions && settingsWasOpen != settings_.open());
    if (input.toggleEdit) {
        cancelDrag();
        editing_ = !editing_;
    }
    const auto oldest = std::max(0ms, captured - 5min);
    const auto* viewport = ImGui::GetMainViewport();
    const auto& style = ImGui::GetStyle();
    const auto titleHeight = titleBar_.height();
    ImGui::SetNextWindowPos({viewport->WorkPos.x, viewport->WorkPos.y + titleHeight});
    ImGui::SetNextWindowSize({viewport->WorkSize.x, std::max(1.f, viewport->WorkSize.y - titleHeight)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {style.WindowPadding.x, style.ItemSpacing.y});
    // The Vulkan render-pass clear already supplies the opaque canvas.
    ImGui::Begin("Hardware history", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    const auto finishWindow = [&] {
        // ImGui decides scrollbar visibility using the preceding layout. Resolve a changed
        // fit before retaining the plot width across subsequent samples and scroll frames.
        const auto* host = ImGui::GetCurrentWindow();
        const float content = ImTrunc64(host->DC.CursorMaxPos.y - host->DC.CursorStartPos.y);
        const float overflow = content + 2 * host->WindowPadding.y - host->InnerRect.GetHeight();
        if (host->ScrollbarY != (overflow > 0) || host->Scroll.y > std::max(0.f, overflow)) {
            layoutChanged_ = true;
            motion_.count = pinnedRows_ = 0;
        }
        scrollY_ = ImGui::GetScrollY();
        ImGui::End();
        return input.window;
    };
    const auto& colors = appearance_.palette();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_T, ImGuiInputFlags_RouteGlobal))
        appearance_.choose(appearance_.light() ? ThemeChoice::dark : ThemeChoice::light);
    auto sameLineIfFits = [&](float width, float right) {
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x * 2 + width <= right)
            ImGui::SameLine();
    };
    const auto end =
        liveEdge_.advance(captured, settings_.samplingInterval().duration(), now, appearance_.animateTransitions);
    view_.advanceZoom(end, oldest, now, appearance_.animateTransitions);
    const auto navigate = [&](auto change) {
        const auto previous = view_.visibleRange(end, oldest);
        change();
        view_.easeNavigationFrom(previous, end, oldest, now, appearance_.animateTransitions);
    };
    const auto follow = [&] { navigate([&] { view_.follow(); }); };
    if (input.toggleFollow) {
        if (following)
            view_.pause(view_.visibleRange(end, oldest).end);
        else
            follow();
    }
    if (editing_ && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
        ImGui::Shortcut(ImGuiKey_Escape, ImGuiInputFlags_RouteGlobal)) {
        if (editor_.dragging())
            editor_.returnToOrigin();
        else {
            editor_.cancelDrag();
            editing_ = false;
            layoutChanged_ = true;
        }
    }
    if (layoutChanged_)
        editor_.advance(editing_, now, appearance_.animateTransitions);
    const bool arranging = editing_ || editor_.transitioning();
    const auto start = ImGui::GetCursorScreenPos();
    const float available = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float gutter = editor_.controls() * (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x);
    const ImVec2 origin{start.x + gutter, start.y};
    const float line = ImGui::GetTextLineHeight();
    const float width = std::max(1.f, available - 2 * gutter);
    const float trayWidth = std::ceil(line * 1.7f);
    const ChartReadouts readouts(width, 4, trayWidth + style.ItemInnerSpacing.x);
    const float plotX = origin.x + readouts.plotLeft(), plotWidth = readouts.plotWidth();
    const float detailLines = contributors_.detailOpen() && inspection_ == Inspection::contributors ? 28.f : 16.f;
    const float inspectorLines =
        reservedLines_.approach(view_.selection() && !editing_ ? detailLines : 0., now, appearance_.animateTransitions);
    const auto adapterCount = std::min(devices.gpus.size(), GpuPercentages::capacity);
    auto graphs = resolveGraphs(settings_.preferences.graphs, devices, gpuSlot_);
    const int rowCount = editor_.displayRows(graphs);
    const auto editRows = [&](GraphEditor::Area area) {
        if (arranging && editor_.draw(settings_.preferences, devices, graphs, focusIndex_, area, input.addGraph, now,
                                      appearance_.animateTransitions)) {
            graphsEdited_ = layoutChanged_ = true;
            motion_.count = pinnedRows_ = 0;
        }
    };
    const auto counts = peakCounts(settings_.preferences);
    peakLabels_.resize(counts.chart || counts.temperature ? rowCount : 0);
    if (!rowCount) {
        plotFocused_ = false;
        resetLiveEdge();
        editor_.cancelDrag();
        ImGui::TextDisabled("%s", editing_ ? "Use + in the title bar to add a graph" : "No graphs selected");
        editRows({start, available, 0});
        return finishWindow();
    }
    const auto visible = std::span(graphs.rows).first(rowCount);
    const auto rowAt = [&](int i) -> const Row& { return rowFor(visible[i], counterSlot_); };
    const auto setFocus = [&](int i) {
        focusIndex_ = i;
        focus_ = visible[i].resource;
    };
    setFocus(std::clamp(focusIndex_, 0, rowCount - 1));
    const auto tracked = visible.first(graphs.count);
    const auto picker = std::ranges::find(tracked, true, &GraphRow::followsAdapter);
    if (picker != tracked.end())
        gpuSlot_ = picker->slot;
    const bool showPicker = adapterCount > 1 && picker != tracked.end();
    const float pickerHeight = showPicker ? ImGui::GetFrameHeightWithSpacing() : 0.f;
    const auto deviceKey = [&](unsigned row) -> std::string_view {
        if (row == graphs.count)
            return editor_.outgoing().device;
        const auto& layout = settings_.preferences.graphs.rows;
        return layout ? std::string_view((*layout)[row].device) : std::string_view{};
    };
    const auto sourceAt = [&](int i) -> const char* {
        const auto row = visible[i];
        if (usesGpuAdapter(row.resource) && row.slot < adapterCount)
            return devices.gpus[row.slot].label.c_str();
        if (row.resource == Resource::disk && row.slot < devices.disks.size())
            return devices.disks[row.slot].name.c_str();
        if (row.resource == Resource::network && row.slot < devices.interfaces.size())
            return devices.interfaces[row.slot].name.c_str();
        if (row.resource == Resource::cpu)
            return settings_.stackCpuByCore() ? "logical CPUs" : "machine";
        if (row.resource == Resource::memory)
            return "machine";
        if (const auto key = deviceKey(i); !key.empty())
            return key.data();
        if (row.resource == Resource::disk)
            return devices.disk.c_str();
        if (row.resource == Resource::network)
            return devices.network.c_str();
        return "Unavailable";
    };
    const auto ioSlotAt = [&](int i) { return ioSlot(visible[i]); };
    const auto entriesAt = [&](unsigned i) {
        const auto& row = rowAt(i);
        if (row.first == Metric::usedRam && history.hasSwap())
            return 5;
        if (visible[i].showsActivity())
            return visible[i].monitor == GpuMonitor::clock ? 2 : 4;
        return 1 + int(row.second != absent) + int(row.stall != absent) + int(row.temperature != absent);
    };
    int maxEntries = 3;
    for (unsigned i = 0; i < graphs.count; ++i)
        maxEntries = std::max(maxEntries, entriesAt(i));
    const float rulerHeight = line + style.ItemSpacing.y;
    const float targetHeight =
        std::max(readouts.minimumHeight(maxEntries, 1.9f),
                 (ImGui::GetContentRegionAvail().y - inspectorLines * line - rulerHeight - pickerHeight) /
                     std::max(1u, graphs.count));
    const auto area = editor_.arrange({start, available, targetHeight});
    const auto rowHeight = area.rowHeight;
    const auto plotOffset = [&](unsigned row) { return readouts.plotTop(entriesAt(row)); };
    const float bottom = area.bottom(rowCount);
    editor_.updateDrag(area, rowCount, now, appearance_.animateTransitions);
    const auto rowY = [&](int i) { return editor_.top(area, i); };
    // Keep the entire moving row above its neighbors, including Vulkan plot callbacks and controls.
    const int raised = editor_.raised();
    auto* list = ImGui::GetWindowDrawList();
    if (raised >= 0) {
        list->ChannelsSplit(2);
        list->ChannelsSetCurrent(1);
        const float y = rowY(raised);
        list->AddRectFilled({start.x, y}, {start.x + available, y + rowHeight}, ImGui::GetColorU32(ImGuiCol_PopupBg),
                            style.FrameRounding);
        list->ChannelsSetCurrent(0);
    }
    // Submit the row controls first so they receive input before the shared plot hit area.
    const float trayHeight = readouts.wide() ? std::floor(line * 1.35f) : line;
    for (int i = 0; i < rowCount; ++i) {
        const auto row = visible[i];
        const float y = rowY(i) + (readouts.wide() ? line - trayHeight * .5f : 0);
        const float x = origin.x + readouts.headingRight() - trayWidth;
        if (!ImGui::IsRectVisible({x, y}, {x + trayWidth, y + trayHeight}))
            continue;
        if (i == area.changing)
            ImGui::PushClipRect({start.x, rowY(i)}, {start.x + available, rowY(i) + area.opening}, true);
        if (i == raised)
            list->ChannelsSetCurrent(1);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos({x, y});
        const bool enabled = settings_.preferences.trayEnabled(row.resource, deviceKey(i));
        if (iconButton("Tray", {trayWidth, trayHeight}, enabled, drawPin) && i != area.changing) {
            settings_.preferences.toggleTray(row.resource, deviceKey(i));
            graphsEdited_ = true;
            layoutChanged_ = true;
        }
        ImGui::SetItemTooltip("%s %s graph in the system tray", enabled ? "Hide" : "Show", row.label());
        ImGui::PopID();
        if (i == raised)
            list->ChannelsSetCurrent(0);
        if (i == area.changing)
            ImGui::PopClipRect();
    }
    ImGui::SetCursorScreenPos(origin);
    if (!arranging && (ImGui::Shortcut(ImGuiKey_F6, ImGuiInputFlags_RouteGlobal) || restorePlotFocus_)) {
        restorePlotFocus_ = false;
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
    }
    if (arranging)
        ImGui::Dummy({width, bottom - origin.y});
    else
        ImGui::InvisibleButton("Hardware samples", {width, bottom - origin.y}, ImGuiButtonFlags_EnableNav);
    const auto mouse = ImGui::GetIO().MousePos;
    const bool rowHovered = !arranging && ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
    const bool hovered = rowHovered && mouse.x >= plotX && mouse.x < plotX + plotWidth;
    const auto wheel = ImGui::GetIO().MouseWheel;
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    }
    auto track = contributors_.takePlotHit();
    if (arranging)
        track.reset();
    const auto relative = std::clamp((mouse.x - plotX) / plotWidth, 0.f, 1.f);
    if (!dragging_ && (hovered || track) && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
        grab_ = Grab{displayedRange_, mouse.x, mouse.x, hovered ? plotWidth : track->width};
    if (grab_) {
        if (ImGui::IsMousePosValid())
            panGrab(mouse.x, end, oldest);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle))
            grab_.reset();
    } else if (!dragging_ && wheel != 0 && ImGui::GetIO().KeyCtrl && (hovered || track)) {
        view_.zoomByWheel(wheel, hovered ? relative : track->fraction, end, oldest, now,
                          appearance_.animateTransitions);
    } else if ((hovered || track) && !dragging_ && !ImGui::GetIO().KeyCtrl) {
        const float delta = std::abs(ImGui::GetIO().MouseWheelH) > std::abs(wheel) ? ImGui::GetIO().MouseWheelH : wheel;
        if (delta != 0)
            view_.panByWheel(delta, end, oldest, now, appearance_.animateTransitions);
    }
    auto range = view_.visibleRange(end, oldest);
    const auto pointerTime = inspectedTime(range, relative);
    if (rowHovered && !grab_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / rowHeight), 0, rowCount - 1);
        setFocus(row);
        if (hovered && mouse.y >= origin.y + row * rowHeight + plotOffset(row)) {
            if (visible[row].resource == Resource::memory)
                contributors_.rankMemoryBy(motion_.rows[row].overSwap(mouse.y) ? MemoryMetric::swap
                                                                               : MemoryMetric::resident);
            dragging_ = true;
            dragX_ = mouse.x;
            cursor_ = pointerTime;
            view_.pin(cursor_, range.end);
        }
    }
    if (dragging_) {
        if (mouse.x != dragX_) {
            dragX_ = mouse.x;
            cursor_ = pointerTime;
            view_.extend(cursor_);
        }
        dragging_ = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }
    plotFocused_ = !arranging && ImGui::IsItemFocused();
    if (plotFocused_ && !grab_) {
        const auto pressed = [](ImGuiKeyChord key) { return ImGui::Shortcut(key, ImGuiInputFlags_Repeat); };
        const int resourceStep = int(pressed(ImGuiKey_DownArrow)) - int(pressed(ImGuiKey_UpArrow));
        if (resourceStep)
            setFocus(std::clamp(focusIndex_ + resourceStep, 0, rowCount - 1));
        if (ImGui::Shortcut(ImGuiKey_Z))
            navigate([&] { view_.setDuration(view_.targetDuration() == 30s ? 5min : 30s); });
        if (ImGui::Shortcut(ImGuiKey_End))
            follow();
        const int page = int(pressed(ImGuiKey_PageDown)) - int(pressed(ImGuiKey_PageUp));
        if (page)
            view_.pan(page * view_.duration() * 4 / 5, end, oldest, now, appearance_.animateTransitions);
        range = view_.visibleRange(end, oldest);
        if (ImGui::Shortcut(ImGuiKey_Space)) {
            if (view_.selection())
                view_.clearSelection();
            else {
                cursor_ = std::max(oldest, range.end - 1ms);
                view_.pin(cursor_, range.end);
            }
        }
        const int move = int(pressed(ImGuiKey_RightArrow)) - int(pressed(ImGuiKey_LeftArrow));
        const int extend =
            int(pressed(ImGuiMod_Shift | ImGuiKey_RightArrow)) - int(pressed(ImGuiMod_Shift | ImGuiKey_LeftArrow));
        if (move || extend) {
            if (!view_.selection())
                cursor_ = std::max(oldest, range.end - 1ms);
            cursor_ = std::clamp(cursor_ + (move + extend) * 1s, oldest, std::max(oldest, end - 1ms));
            if (cursor_ < range.begin || cursor_ >= range.end) {
                view_.pan(cursor_ < range.begin ? cursor_ - range.begin : cursor_ - range.end + 1ms, end, oldest);
                range = view_.visibleRange(end, oldest);
            }
            if (extend && view_.selection())
                view_.extend(cursor_);
            else
                view_.pin(cursor_, range.end);
        }
    }
    displayedRange_ = range;
    const auto pixels = std::max(1, static_cast<int>(std::ceil(plotWidth * ImGui::GetIO().DisplayFramebufferScale.x)));
    const float stackOpacity = stackMix_.approach(settings_.stackCpuByCore(), now, appearance_.animateTransitions);
    if (stacks && stackOpacity > 0)
        stackPlot_.prepare(*stacks, range, pixels, view_.zooming());
    const auto selected = view_.selection();
    const auto inspected = hovered ? pointerTime : (selected ? cursor_ : range.end - 1ms);
    const auto* observation = history.at(inspected);
    std::optional<Milliseconds> hover;
    if (hovered)
        hover = pointerTime;
    const int pointerRow =
        hovered ? std::clamp(static_cast<int>((mouse.y - origin.y) / rowHeight), 0, rowCount - 1) : 0;
    const float rowTop = origin.y + pointerRow * rowHeight;
    const bool overPlot = hovered && mouse.y >= rowTop + plotOffset(pointerRow) &&
                          mouse.y < rowTop + rowHeight - (readouts.wide() ? line * .5f : 5);
    const bool retain = layer && painter && raised < 0 && !editor_.transitioning() &&
                        (!overPlot || (ImGui::GetIO().MouseSource != ImGuiMouseSource_TouchScreen &&
                                       !ImGui::GetCurrentContext()->NavHighlightItemUnderNav)) &&
                        !dragging_ && following == view_.targetingLive() && !settings_.moving() &&
                        !settings_.needsFocus() && !appearance_.moving() && !inspectorOpacity_.moving() &&
                        !reservedLines_.moving() && !stackMix_.moving() && !popupChanging() &&
                        !ImGui::IsAnyItemActive();
    motion_.body = ImGui::GetFont();
    motion_.face = &valueTypeface();
    motion_.line = line;
    motion_.muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    if (retain) {
        motion_.count = rowCount;
        motion_.pixels = pixels;
        motion_.stacked = stackOpacity == 1;
        if (hovered) {
            ImRect hit{{plotX, origin.y}, {plotX + plotWidth, bottom}};
            hit.ClipWith(ImGui::GetCurrentWindow()->ClipRect);
            motion_.hover = PlotLayout::Hover{.fraction = relative,
                                              .row = overPlot ? pointerRow : -1,
                                              .hitMin = hit.Min,
                                              .hitMax = hit.Max,
                                              .pointer = mouse,
                                              .size = previousSize,
                                              .direction = previousDirection};
        }
        layer->attach(*ImGui::GetWindowDrawList());
    }
    auto paintRows = [&](Milliseconds time) {
        const auto label = [retain](double value, Unit unit) { return retain ? Label{} : formatValue(value, unit); };
        const auto* sample = history.at(time);
        const auto paintedSelection = view_.selection();
        auto* draw = ImGui::GetWindowDrawList();
        for (int i = 0; i < rowCount; ++i) {
            if (i == raised)
                draw->ChannelsSetCurrent(1);
            const auto& row = rowAt(i);
            const float top = rowY(i);
            const float rowBottom = top + area.height(i);
            if (i == area.changing)
                draw->PushClipRect({start.x, top}, {start.x + available, top + area.opening}, true);
            const auto slot = visible[i].slot;
            const auto& series = colors.series(visible[i].resource);
            auto& plot = plots_[i];
            const auto limit = axisLimit(plot, row, visible[i], history, view_.following());
            const auto* source = sourceAt(i);
            const auto readings =
                rowReadings(history, sample, time, visible[i], row, view_.following() && !hovered && !selected);
            const auto summary = row.unit == Unit::bytesPerSecond ? readings[0] + readings[1] : readings[0];
            const float plotTop = top + plotOffset(i), plotEnd = rowBottom - (readouts.wide() ? line * .5f : 5);
            const float band = row.stall == absent ? 0 : std::clamp((plotEnd - plotTop) * .17f, .4f * line, line);
            auto& pane = motion_.rows[i];
            pane = {visible[i], {plotX, plotTop}, {plotX + plotWidth, plotEnd}, band, limit, readings, {}, {}, {}};
            const bool swap = row.first == Metric::usedRam && std::isfinite(plot.peak(Metric::swapFraction));
            if (swap)
                pane.swapHeight = std::min((plotEnd - plotTop) * .28f, line * 1.7f);
            pane.sourceHint = readouts.heading({origin.x, top}, row.name, *source ? source : "no device",
                                               label(summary, row.unit), label(limit, row.unit),
                                               retain ? &pane.summary : nullptr, retain ? &pane.maximum : nullptr,
                                               swap                           ? 5
                                               : row.first == Metric::usedRam ? 3
                                                                              : std::max(3, entriesAt(i)),
                                               swap);
            int column = 0;
            auto legend = [&](const char* name, unsigned index, ImU32 color, bool plotted = true) {
                readouts.entry({origin.x, top + (readouts.wide() ? 0 : readouts.headingLines() * line)}, column++, name,
                               label(readings[index], legendUnit(visible[i], row, index)), color, plotted,
                               retain ? &pane.legends[index] : nullptr, swap);
            };
            legend(row.first == Metric::gpuBusy && (slot >= adapterCount || !devices.gpus[slot].hasUtilization)
                       ? "Unavailable"
                       : row.firstLabel,
                   0, series.primary);
            if (visible[i].showsActivity()) {
                const auto color = ImGui::GetColorU32(ImGuiCol_Text);
                if (visible[i].monitor == GpuMonitor::clock)
                    legend("RC6 sleep", 1, color, false);
                else {
                    legend("Clock", 1, color, false);
                    legend("GT traffic", 2, color, false);
                    legend("GPU power", 3, color, false);
                }
            }
            if (row.second != absent)
                legend(row.secondLabel, 1, series.secondary);
            if (swap) {
                legend("Swap used", 3, colors.series(Resource::disk).primary);
                legend("Swap total", 4, motion_.muted, false);
            }
            if (row.stall != absent)
                legend("System stall", 2, colors.pressure);
            if (row.temperature != absent)
                legend("Temp 0–120", 3, colors.temperature);
            if (readouts.wide())
                draw->AddLine({origin.x, rowBottom - 1}, {origin.x + width, rowBottom - 1}, colors.divider);
            const auto count = settings_.preferences.hoverContributors;
            const bool inspectRow = !retain && hovered && mouse.y >= plotTop && mouse.y < plotEnd;
            if (inspectRow && visible[i].showsActivity() && ImGui::BeginTooltip()) {
                TooltipText text;
                writeGpuActivity(text, history.activityAt(slot, time), visible[i].monitor);
                ImGui::EndTooltip();
            }
            const bool inspectContributors = inspectRow && count && !visible[i].showsActivity();
            auto scope = inspectContributors ? contributorScope(visible[i], devices, counterSlot_) : ContributorScope{};
            pane.setMemoryScope(scope, mouse.y);
            const bool hasReading = inspectContributors && hasChartReading(visible[i].resource, readings, scope.memory);
            const auto contributors = hoveredContributors(inspectContributors ? workloads : nullptr, scope, time, range,
                                                          hasReading, hoverRanking_);
            if (!retain)
                paintPlot(*draw, i, pane, range, painter, paintedSelection, hover, stacks, stackOpacity, false,
                          contributors.highlight);
            if (!retain && row.first == Metric::cpu && stacks && stackOpacity > 0 && settings_.stackCpuByCore() &&
                hover && mouse.y >= plotTop && mouse.y < plotEnd - band) {
                const auto* span = stackPlot_.at(*hover);
                inspectCpuStack(span, *stacks, pane.min, {plotWidth, plotEnd - band - plotTop}, colors, stackOpacity,
                                *hover);
            }
            if (inspectContributors)
                drawContributorTooltip(workloads, scope, hoverRanking_, count, hasReading,
                                       unavailableAttribution(scope.resource), contributors, &cycleRanking_);
            if (i == area.changing) {
                // Fade the complete clipped row, including custom Vulkan strokes and the tray pin.
                draw->AddRectFilled({start.x, top}, {start.x + available, top + area.opening},
                                    ImGui::GetColorU32(ImGuiCol_WindowBg, 1 - area.opening / area.full));
                draw->PopClipRect();
            }
            if (i == raised)
                draw->ChannelsSetCurrent(0);
        }
    };
    motion_.tickY = ImGui::GetCursorScreenPos().y;
    motion_.rulerRight = origin.x + width;
    ImGui::Dummy({width, line});
    bool adapterChanged = false;
    if (showPicker) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("GPU adapter");
        sameLineIfFits(line * 12, origin.x + width);
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, line * 31));
        if (ImGui::BeginCombo("##GPU adapter", devices.gpus[gpuSlot_].label.c_str())) {
            for (std::size_t slot = 0; slot < adapterCount; ++slot) {
                if (ImGui::Selectable(devices.gpus[slot].label.c_str(), slot == gpuSlot_)) {
                    gpuSlot_ = slot;
                    for (auto& row : visible)
                        if (row.followsAdapter)
                            row.bindAdapter(static_cast<unsigned>(slot), devices.gpus[slot]);
                    adapterChanged = true;
                }
                if (slot == gpuSlot_)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }
    for (int i = 0; i < rowCount; ++i) {
        const auto& row = rowAt(i);
        plots_[i].prepare(history, range, pixels, visible[i].slot, ioSlotAt(i), metricMask(row),
                          peakMetricMask(row, peakCounts(settings_.preferences)),
                          !painter            ? ChartCapture::visible
                          : view_.following() ? ChartCapture::following
                                              : ChartCapture::pinned);
    }
    const auto inspector = inspectorState();
    if (displayedInspector_ && inspector != *displayedInspector_)
        inspectorOpacity_.snap(.25);
    displayedInspector_ = inspector;
    const auto opacity = inspectorOpacity_.approach(1, now, appearance_.animateTransitions);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, static_cast<float>(opacity));
    if (selected && !arranging) {
        ImGui::SetNextItemWidth(std::min(width, ImGui::GetFontSize() * 10.f));
        if (ImGui::BeginCombo("##Inspected resource", rowAt(focusIndex_).name)) {
            for (int i = 0; i < rowCount; ++i) {
                ImGui::PushID(i);
                char label[320];
                std::snprintf(label, sizeof label, "%s   %s", rowAt(i).name, sourceAt(i));
                if (ImGui::Selectable(label, focusIndex_ == i))
                    setFocus(i);
                if (focusIndex_ == i)
                    ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        sameLineIfFits(ImGui::CalcTextSize("Clear selection").x + 2 * style.FramePadding.x, origin.x + width);
        if (ImGui::SmallButton("Clear selection"))
            view_.clearSelection();
        const bool point = selected->begin == selected->end;
        if (selected->end < 0ms || (!point && selected->end == 0ms))
            ImGui::TextUnformatted("Selection precedes capture");
        else if ((point ? selected->end < oldest : selected->end <= oldest) && oldest > 0ms)
            ImGui::TextUnformatted("Selection outside retained history");
        else if (!workloads || usesGpuAdapter(visible[focusIndex_].resource)) {
            inspector_.draw(history, *selected, captured, focus_, visible[focusIndex_].slot, ioSlotAt(focusIndex_),
                            visible[focusIndex_].showsBuffers());
            const auto scope = contributorScope(visible[focusIndex_], devices, counterSlot_);
            if (workloads && !visible[focusIndex_].showsActivity() &&
                workloads->hasClientObservations(scope.resource, scope.device)) {
                const auto* clients = selectedClients(*workloads, scope, history, *selected);
                TooltipText text;
                writeContributors(text, workloads, scope, hoverRanking_, 3, true, nullptr, {.device = clients});
            }
        } else {
            const auto radioWidth = [&](const char* label) {
                return ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
            };
            if (ImGui::RadioButton("Interval", inspection_ == Inspection::interval))
                inspection_ = Inspection::interval;
            sameLineIfFits(radioWidth("Contributors"), origin.x + width);
            if (ImGui::RadioButton("Contributors", inspection_ == Inspection::contributors))
                inspection_ = Inspection::contributors;
            sameLineIfFits(radioWidth("Observed workloads"), origin.x + width);
            if (ImGui::RadioButton("Observed workloads", inspection_ == Inspection::observed))
                inspection_ = Inspection::observed;
            if (inspection_ == Inspection::contributors) {
                if (const auto time = contributors_.draw(
                        *workloads, history, captured, *selected, range, cursor_, focus_, dragging_, hover, colors,
                        settings_.preferences.peakLabels, settings_.preferences.hoverContributors, painter,
                        retain && opacity == 1., contributorScope(visible[focusIndex_], devices, counterSlot_).device,
                        labelMotion())) {
                    cursor_ = *time;
                    if (ImGui::GetIO().KeyShift)
                        view_.extend(cursor_);
                    else
                        view_.pin(cursor_, range.end);
                }
            } else if (inspection_ == Inspection::observed)
                workloadInspector_.draw(*workloads, *selected, history.hasSwap());
            else
                inspector_.draw(history, *selected, captured, focus_, visible[focusIndex_].slot, ioSlotAt(focusIndex_));
        }
    }
    ImGui::PopStyleVar();
    layoutChanged_ |= adapterChanged || inspectorState() != initialInspector || following != view_.targetingLive();
    if (tracks.retained() && tracks.hovered()) {
        const auto bounds = tracks.hitBounds();
        motion_.hover = PlotLayout::Hover{.row = tracks.rowAt(mouse).value_or(-1),
                                          .hitMin = {bounds.x, bounds.y},
                                          .hitMax = {bounds.z, bounds.w},
                                          .pointer = mouse,
                                          .size = previousSize,
                                          .direction = previousDirection};
    }
    paintRows(hover.value_or(selected ? cursor_ : range.end - 1ms));
    if (!retain)
        drawRuler(*ImGui::GetWindowDrawList(), range, hover, observation != nullptr);
    editRows(area);
    if (raised >= 0)
        list->ChannelsMerge();
    // ImGui records pending delayed hints for both mouse hover and keyboard focus.
    // Once a static hint is visible, the widget can stay in the window layer until the next input.
    const bool waitingForHint = context.HoverItemDelayId && !context.TooltipPreviousWindow;
    if (retain) {
        drawNumbers(*layer);
        const bool tooltipReady =
            !hover || !motion_.hover || updateTooltip(*layer, range, history, devices, workloads, stacks, *hover, true);
        drawLayer(range, *painter, *layer, hover, observation != nullptr, stacks);
        if (!tooltipReady || (tracks.hovered() && !tracks.retained()) || waitingForHint || ImGui::IsAnyItemActive() ||
            popupChanging())
            motion_.count = 0;
    }
    const auto pendingLayout = [](const ImGuiWindow* window) {
        if (window->Active && (window->Flags & (ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_Modal)) &&
            (window->ContentSize.x != ImTrunc64(window->DC.CursorMaxPos.x - window->DC.CursorStartPos.x) ||
             window->ContentSize.y != ImTrunc64(window->DC.CursorMaxPos.y - window->DC.CursorStartPos.y)))
            return true;
        // Settings requests automatic height every frame. Its content extents above tell us when it has settled.
        const bool fitting =
            !(window->Flags & ImGuiWindowFlags_Modal) && (window->AutoFitFramesX > 0 || window->AutoFitFramesY > 0);
        return window->Active && (window->HiddenFramesCannotSkipItems > 0 || fitting ||
                                  window->ScrollTarget.x != FLT_MAX || window->ScrollTarget.y != FLT_MAX);
    };
    if (motion_.count && (((overPlot || selected || !context.OpenPopupStack.empty() || context.TooltipPreviousWindow) &&
                           std::ranges::any_of(context.Windows, pendingLayout)) ||
                          context.NavMoveSubmitted || context.NavHighlightActivatedTimer > 0))
        motion_.count = 0;
    pinShowsWorkloads_ = (hover && settings_.preferences.hoverContributors) ||
                         (selected && (usesGpuAdapter(focus_) || inspection_ != Inspection::interval));
    if (painter && !view_.following() && !animating() && !layoutChanged_ && !dragging_ &&
        (context.OpenPopupStack.empty() || motion_.count) && !settings_.needsFocus() && !ImGui::IsAnyItemActive() &&
        !waitingForHint && !popupChanging() && !context.NavMoveSubmitted &&
        std::ranges::none_of(context.Windows, pendingLayout)) {
        pinnedRows_ = rowCount;
        pinnedInputs_ = pinInputs(history, captured, stacks, workloads);
    }
    if (selected && (layoutChanged_ || inspectorOpacity_.moving() || reservedLines_.moving()))
        motion_.count = 0;
    if ((motion_.count || pinnedRows_) && layoutDevices_ != devices)
        layoutDevices_ = devices;
    return finishWindow();
}
} // namespace procglass
