#include "app/HardwareTimeline.hpp"
#include "app/ChartReadouts.hpp"
#include "app/ContributorTooltip.hpp"
#include "app/CpuStackView.hpp"
#include "app/FrameWork.hpp"
#include "app/PeakLabels.hpp"
#include "app/Typography.hpp"
#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace procglass {
using namespace std::chrono_literals;
namespace {
constexpr auto absent = Metric::count;
struct Row {
    const char* name;
    const char* firstLabel;
    const char* secondLabel;
    Metric first, second, stall;
    Unit unit;
};
constexpr std::array<Row, 6> rows{
    {{"CPU", "Busy", "", Metric::cpu, absent, Metric::cpuStall, Unit::percent},
     {"RAM", "Used RAM", "Anon resident", Metric::usedRam, Metric::residentAnon, Metric::memoryStall, Unit::bytes},
     {"Disk", "Read", "Write", Metric::diskRead, Metric::diskWrite, Metric::ioStall, Unit::bytesPerSecond},
     {"Network", "Receive", "Transmit", Metric::receive, Metric::transmit, absent, Unit::bytesPerSecond},
     {"GPU", "Busy", "", Metric::gpuBusy, absent, absent, Unit::percent},
     {"VRAM", "Used VRAM", "Capacity", Metric::vramUsed, Metric::vramTotal, absent, Unit::bytes}}};

double axisLimit(const HardwarePlot& plot, const Row& row) {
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

void paintSeries(const HardwarePlot& plot, TimeRange range, Metric metric, double limit, ImVec2 origin, float width,
                 float height, ImU32 color, bool filled, float opacity = 1.f) {
    if (!std::isfinite(limit) || limit <= 0)
        return;
    auto* draw = ImGui::GetWindowDrawList();
    TraceChartVertices trace(draw->VtxBuffer.Size);
    const double pixelsPerMs = double(width) / (range.end - range.begin).count();
    const float bottom = origin.y + height;
    color = (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(255 * opacity) << IM_COL32_A_SHIFT);
    const auto fill = (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(64 * opacity) << IM_COL32_A_SHIFT);
    Milliseconds previousEnd{};
    float previousY = noReading;
    for (auto part : plot.spans(metric).parts)
        for (const auto& span : part) {
            const float left = origin.x + pixelsPerMs * (std::max(span.begin, range.begin) - range.begin).count();
            const float right = origin.x + pixelsPerMs * (std::min(span.end, range.end) - range.begin).count();
            const float y = bottom - 1 - std::clamp(span.peak / limit, 0.0, 1.0) * (height - 1);
            if (filled)
                draw->AddRectFilled({left, y}, {right, bottom}, fill);
            if (previousEnd == span.begin && std::isfinite(previousY))
                draw->AddLine({left, previousY}, {left, y}, color, 1.3f);
            draw->AddLine({left, y}, {right, y}, color, 1.3f);
            previousY = y;
            previousEnd = span.end;
        }
}
} // namespace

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
void HardwareTimeline::draw(const HardwareHistory& history, Milliseconds captured, const DeviceNames& devices,
                            const WorkloadHistory* workloads, double now, const CpuStackHistory* stacks,
                            float titleHeight) {
    const auto initialMode = appearance_.animateTransitions;
    const auto initialInspector = inspectorState();
    const bool settingsWasOpen = settings_.open();
    layoutChanged_ = false;
    const auto oldest = std::max(0ms, captured - 5min);
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->WorkPos.x, viewport->WorkPos.y + titleHeight});
    ImGui::SetNextWindowSize({viewport->WorkSize.x, std::max(1.f, viewport->WorkSize.y - titleHeight)});
    ImGui::Begin("Hardware history", nullptr,
                 (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse) |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    const auto& colors = appearance_.palette();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_T, ImGuiInputFlags_RouteGlobal))
        appearance_.choose(appearance_.light() ? ThemeChoice::dark : ThemeChoice::light);
    const auto toolbar = ImGui::GetCursorScreenPos();
    const auto& style = ImGui::GetStyle();
    const float gearX = toolbar.x + std::max(0.f, ImGui::GetContentRegionAvail().x - SettingsDialog::buttonSize());
    auto sameLineIfFits = [&](float width, float right) {
        if (ImGui::GetItemRectMax().x + style.ItemSpacing.x * 2 + width <= right)
            ImGui::SameLine();
    };
    ImGui::PushFont(nullptr, style.FontSizeBase * 1.4f);
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(gearX - ImGui::GetWindowPos().x - style.ItemSpacing.x);
    ImGui::TextUnformatted("Hardware history");
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    const bool showFollow = !editing_ && !view_.following();
    if (showFollow)
        sameLineIfFits(ImGui::CalcTextSize("Follow live").x + 2 * style.FramePadding.x, gearX);
    const bool clickedFollow = showFollow && ImGui::SmallButton("Follow live");
    const char* editLabel = editing_ ? "Done editing" : "Edit graphs";
    sameLineIfFits(ImGui::CalcTextSize(editLabel).x + 2 * style.FramePadding.x, gearX);
    if (ImGui::SmallButton(editLabel)) {
        cancelDrag();
        editing_ = !editing_;
        layoutChanged_ = true;
    }
    settings_.draw({gearX, toolbar.y}, appearance_, now);
    ImGui::Separator();
    const auto end =
        liveEdge_.advance(captured, settings_.samplingInterval().duration(), now, appearance_.animateTransitions);
    view_.advanceZoom(end, oldest, now, appearance_.animateTransitions);
    const auto navigate = [&](auto change) {
        const auto previous = view_.visibleRange(end, oldest);
        change();
        view_.easeNavigationFrom(previous, end, oldest, now, appearance_.animateTransitions);
    };
    const auto follow = [&] { navigate([&] { view_.follow(); }); };
    if (clickedFollow)
        follow();
    const auto origin = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetTextLineHeight();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const ChartReadouts readouts(width, 3);
    const float plotX = origin.x + readouts.plotLeft(), plotWidth = readouts.plotWidth();
    const float detailLines = contributors_.detailOpen() && inspection_ == Inspection::contributors ? 28.f : 16.f;
    const float inspectorLines =
        reservedLines_.approach(view_.selection() ? detailLines : 4.5, now, appearance_.animateTransitions);
    const auto adapterCount = std::min(devices.gpus.size(), GpuPercentages::capacity);
    auto graphs = resolveGraphs(settings_.preferences.graphs, devices, gpuSlot_);
    const int rowCount = static_cast<int>(graphs.count);
    if (editing_) {
        if (editor_.draw(settings_.preferences.graphs, devices, graphs, focusIndex_))
            graphsEdited_ = true;
        if (!ImGui::GetDragDropPayload() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
            ImGui::Shortcut(ImGuiKey_Escape)) {
            editing_ = false;
            layoutChanged_ = true;
        }
        plotFocused_ = false;
        scrollY_ = ImGui::GetScrollY();
        ImGui::End();
        return;
    }
    if (!rowCount) {
        ImGui::TextDisabled("No graphs selected");
        ImGui::End();
        return;
    }
    const auto visible = std::span(graphs.rows).first(rowCount);
    const auto rowAt = [&](int i) -> const Row& { return rows[static_cast<unsigned>(visible[i].resource)]; };
    const auto setFocus = [&](int i) {
        focusIndex_ = i;
        focus_ = visible[i].resource;
    };
    setFocus(std::clamp(focusIndex_, 0, rowCount - 1));
    const auto picker = std::ranges::find(visible, true, &GraphRow::followsAdapter);
    if (picker != visible.end())
        gpuSlot_ = picker->slot;
    const bool showPicker = adapterCount > 1 && picker != visible.end();
    const float pickerHeight = showPicker ? ImGui::GetFrameHeightWithSpacing() : 0.f;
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
        if (settings_.preferences.graphs.rows && !(*settings_.preferences.graphs.rows)[i].device.empty())
            return (*settings_.preferences.graphs.rows)[i].device.c_str();
        if (row.resource == Resource::disk)
            return devices.disk.c_str();
        if (row.resource == Resource::network)
            return devices.network.c_str();
        return "Unavailable";
    };
    const auto ioSlotAt = [&](int i) -> std::size_t {
        const auto row = visible[i];
        return row.resource == Resource::disk || row.resource == Resource::network ? row.slot : primaryIoDevice;
    };
    const float rowHeight =
        std::max(readouts.minimumHeight(3, 1.9f),
                 (ImGui::GetContentRegionAvail().y - inspectorLines * line - 12 - pickerHeight) / rowCount);
    const auto plotOffset = [&](unsigned row) {
        const auto entries = 1 + int(rowAt(row).second != absent) + int(rowAt(row).stall != absent);
        return readouts.plotTop(entries);
    };
    const float bottom = origin.y + rowCount * rowHeight;
    if (ImGui::Shortcut(ImGuiKey_F6, ImGuiInputFlags_RouteGlobal) || restorePlotFocus_) {
        restorePlotFocus_ = false;
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
    }
    ImGui::InvisibleButton("Hardware samples", {width, bottom - origin.y}, ImGuiButtonFlags_EnableNav);
    const auto mouse = ImGui::GetIO().MousePos;
    const bool rowHovered = ImGui::IsItemHovered();
    const bool hovered = rowHovered && mouse.x >= plotX && mouse.x < plotX + plotWidth;
    const auto wheel = ImGui::GetIO().MouseWheel;
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    }
    const auto track = contributors_.takePlotHit();
    const auto relative = std::clamp((mouse.x - plotX) / plotWidth, 0.f, 1.f);
    if (!dragging_ && (hovered || track) && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
        grab_ = Grab{displayedRange_, mouse.x, mouse.x, hovered ? plotWidth : track->width};
    if (grab_) {
        if (ImGui::IsMousePosValid() && grab_->lastX != mouse.x) {
            const auto span = grab_->range.end - grab_->range.begin;
            const auto shift =
                Milliseconds{std::lround((double(mouse.x) - grab_->startX) * span.count() / grab_->width)};
            view_.setDuration(span);
            view_.panFrom(grab_->range.end, -shift, end, oldest);
            grab_->lastX = mouse.x;
        }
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
    const auto xAt = [&](Milliseconds t) {
        return plotX + plotWidth * (t - range.begin).count() / view_.duration().count();
    };
    const auto pointerTime =
        range.begin + Milliseconds{std::min(view_.duration().count() - 1,
                                            static_cast<Milliseconds::rep>(relative * view_.duration().count()))};
    if (rowHovered && !grab_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / rowHeight), 0, rowCount - 1);
        setFocus(row);
        if (hovered && mouse.y >= origin.y + row * rowHeight + plotOffset(row)) {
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
    plotFocused_ = ImGui::IsItemFocused();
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
    // A wide time range can glide by half a framebuffer pixel per frame at a lower redraw rate.
    liveFrameMs_ = std::clamp(view_.duration().count() / (2L * pixels), 16L, 100L);
    const float stackOpacity = stackMix_.approach(settings_.stackCpuByCore(), now, appearance_.animateTransitions);
    if (stacks && stackOpacity > 0)
        stackPlot_.prepare(*stacks, range, pixels);
    const auto selected = view_.selection();
    const auto inspected = hovered ? pointerTime : (selected ? cursor_ : range.end - 1ms);
    const auto* observation = history.at(inspected);
    std::optional<Milliseconds> hover;
    if (hovered)
        hover = pointerTime;
    auto paintRows = [&](Milliseconds time) {
        const auto* sample = history.at(time);
        const auto paintedSelection = view_.selection();
        auto* draw = ImGui::GetWindowDrawList();
        const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
        for (int i = 0; i < rowCount; ++i) {
            const auto& row = rowAt(i);
            const float top = origin.y + i * rowHeight;
            const auto slot = visible[i].slot;
            const auto& plot = plots_[i];
            const auto limit = axisLimit(plot, row);
            const auto maxLabel = formatValue(limit, row.unit);
            const auto* source = sourceAt(i);
            const auto value = [&](Metric m) {
                if (m == Metric::vramUsed || m == Metric::vramTotal || ioSlotAt(i) != primaryIoDevice)
                    return history.valueAt(m, time, slot, ioSlotAt(i));
                return sample ? sample->value(m, slot) : noReading;
            };
            const auto summary =
                row.unit == Unit::bytesPerSecond ? value(row.first) + value(row.second) : value(row.first);
            readouts.heading({origin.x, top}, row.name, *source ? source : "no device", formatValue(summary, row.unit),
                             maxLabel);
            int column = 0;
            auto legend = [&](const char* name, Metric m, Unit unit, ImU32 color) {
                readouts.entry({origin.x, top + (readouts.wide() ? 0 : readouts.headingLines() * line)}, column++, name,
                               formatValue(value(m), unit), color);
            };
            legend(row.first == Metric::gpuBusy && (slot >= adapterCount || !devices.gpus[slot].hasUtilization)
                       ? "Unavailable"
                       : row.firstLabel,
                   row.first, row.unit, colors.primary);
            if (row.second != absent)
                legend(row.secondLabel, row.second, row.unit, colors.secondary);
            if (row.stall != absent)
                legend("System stall", row.stall, Unit::percent, colors.pressure);
            const float plotTop = top + plotOffset(i), plotEnd = top + rowHeight - (readouts.wide() ? line * .5f : 5);
            const float band = row.stall == absent ? 0 : std::clamp((plotEnd - plotTop) * .17f, .4f * line, line);
            drawChartGrid({plotX, plotTop}, {plotX + plotWidth, plotEnd}, plotEnd - band, range, colors.background,
                          colors.grid);
            if (readouts.wide())
                draw->AddLine({origin.x, top + rowHeight - 1}, {origin.x + width, top + rowHeight - 1}, colors.divider);
            const bool cpu = row.first == Metric::cpu;
            if (!cpu || stackOpacity < 1)
                paintSeries(plot, range, row.first, limit, {plotX, plotTop}, plotWidth, plotEnd - band - plotTop,
                            colors.primary, true, cpu ? 1 - stackOpacity : 1);
            if (cpu && stackOpacity > 0 && stacks)
                drawCpuStack(stackPlot_, *stacks, range, {plotX, plotTop}, {plotWidth, plotEnd - band - plotTop},
                             colors, stackOpacity, hovered && settings_.stackCpuByCore() ? hover : std::nullopt);
            if (row.second != absent)
                paintSeries(plot, range, row.second, limit, {plotX, plotTop}, plotWidth, plotEnd - band - plotTop,
                            colors.secondary, false);
            if (band) {
                draw->AddLine({plotX, plotEnd - band}, {plotX + plotWidth, plotEnd - band}, colors.divider);
                paintSeries(plot, range, row.stall, 1, {plotX, plotEnd - band + 1}, plotWidth, band - 1,
                            colors.pressure, true);
            }
            draw->PushClipRect({plotX, plotTop}, {plotX + plotWidth, plotEnd}, true);
            if (paintedSelection) {
                draw->AddRectFilled({xAt(paintedSelection->begin), plotTop}, {xAt(paintedSelection->end), plotEnd},
                                    colors.selectionFill);
                draw->AddLine({xAt(paintedSelection->begin), plotTop}, {xAt(paintedSelection->begin), plotEnd},
                              colors.selectionEdge);
            }
            if (settings_.preferences.peakLabels) {
                static constexpr ChartPeaks empty;
                const std::array series{PeakSeries{plot.recordedPeaks(row.first), row.firstLabel, row.unit, limit,
                                                   colors.primary, plotTop, plotEnd - band},
                                        PeakSeries{row.second == absent ? empty : plot.recordedPeaks(row.second),
                                                   row.secondLabel, row.unit, limit, colors.secondary, plotTop,
                                                   plotEnd - band},
                                        PeakSeries{row.stall == absent ? empty : plot.recordedPeaks(row.stall), "Stall",
                                                   Unit::percent, 1, colors.pressure, plotEnd - band + 1, plotEnd}};
                drawPeakLabels(range, {plotX, plotTop}, {plotX + plotWidth, plotEnd}, series,
                               settings_.preferences.peakLabels,
                               hover ? std::optional<float>(xAt(*hover)) : std::nullopt);
            }
            if (hover)
                draw->AddLine({xAt(*hover), plotTop}, {xAt(*hover), plotEnd}, textColor);
            draw->PopClipRect();
            if (settings_.preferences.hoverContributors && hovered && mouse.y >= plotTop && mouse.y < plotEnd) {
                const auto resource = visible[i].resource;
                const char* unavailable = nullptr;
                if (resource == Resource::network)
                    unavailable = "Per-interface process traffic unavailable";
                const bool namedDisk = resource == Resource::disk &&
                                       (slot >= devices.disks.size() || devices.disks[slot].name != devices.disk);
                drawContributorTooltip(
                    workloads, time,
                    {resource, {}, {}, (usesGpuAdapter(resource) || namedDisk) ? slot : primaryIoDevice}, hoverRanking_,
                    settings_.preferences.hoverContributors,
                    std::isfinite(value(row.first)) || (resource == Resource::disk && std::isfinite(value(row.second))),
                    unavailable);
            }
        }
    };
    {
        ValueFont values;
        if (readouts.wide()) {
            const float y = ImGui::GetCursorScreenPos().y;
            const auto grid = timeGridSpacing(view_.duration());
            auto lastRight = plotX - line;
            for (auto tick = (range.begin / grid) * grid; tick < range.end; tick += grid) {
                char label[32];
                std::snprintf(label, sizeof label, "%.1f s", tick.count() / 1000.);
                const float w = ImGui::CalcTextSize(label).x, x = xAt(tick) - w / 2;
                if (x >= plotX && x + w <= plotX + plotWidth && x >= lastRight + line) {
                    ImGui::GetWindowDrawList()->AddText({x, y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
                    lastRight = x + w;
                }
            }
            ImGui::Dummy({width, line});
        }
    }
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
                            row.slot = static_cast<unsigned>(slot);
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
        std::uint32_t mask = 1u << static_cast<unsigned>(row.first);
        for (auto metric : {row.second, row.stall})
            if (metric != absent)
                mask |= 1u << static_cast<unsigned>(metric);
        if (row.first == Metric::usedRam)
            mask |= 1u << static_cast<unsigned>(Metric::ramTotal);
        plots_[i].prepare(history, captured, range, pixels, visible[i].slot, ioSlotAt(i), mask,
                          settings_.preferences.peakLabels > 0);
    }
    {
        ValueFont values;
        ImGui::TextDisabled("%.1f to %.1f s since capture", range.begin.count() / 1000.0, range.end.count() / 1000.0);
        if (hovered || selected) {
            sameLineIfFits(ImGui::CalcTextSize("No observation at 99999.999 s").x, origin.x + width);
            if (inspected < 0ms)
                ImGui::TextUnformatted("Before capture");
            else if (!observation)
                ImGui::Text("No observation at %.3f s", inspected.count() / 1000.0);
            else
                ImGui::Text(hovered ? "Inspect %.3f s" : "Pinned %.3f s", inspected.count() / 1000.0);
        }
    }
    const auto inspector = inspectorState();
    if (displayedInspector_ && inspector != *displayedInspector_)
        inspectorOpacity_.snap(.25);
    displayedInspector_ = inspector;
    const auto opacity = inspectorOpacity_.approach(1, now, appearance_.animateTransitions);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, static_cast<float>(opacity));
    if (selected) {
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
        else if (!workloads || usesGpuAdapter(focus_) ||
                 (focus_ == Resource::disk && (visible[focusIndex_].slot >= devices.disks.size() ||
                                               devices.disks[visible[focusIndex_].slot].name != devices.disk)))
            inspector_.draw(history, *selected, captured, focus_, visible[focusIndex_].slot, ioSlotAt(focusIndex_));
        else {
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
                        settings_.preferences.peakLabels, settings_.preferences.hoverContributors)) {
                    cursor_ = *time;
                    if (ImGui::GetIO().KeyShift)
                        view_.extend(cursor_);
                    else
                        view_.pin(cursor_, range.end);
                }
            } else if (inspection_ == Inspection::observed)
                workloadInspector_.draw(*workloads, *selected);
            else
                inspector_.draw(history, *selected, captured, focus_, visible[focusIndex_].slot, ioSlotAt(focusIndex_));
        }
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped("Hover to inspect, drag to select, scroll to look back, or Ctrl+scroll to zoom.");
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleVar();
    layoutChanged_ = layoutChanged_ || adapterChanged || inspectorState() != initialInspector ||
                     initialMode != appearance_.animateTransitions || settings_.needsFocus() ||
                     (!appearance_.animateTransitions && settingsWasOpen != settings_.open());
    scrollY_ = ImGui::GetScrollY();
    paintRows(hover.value_or(selected ? cursor_ : range.end - 1ms));
    if (plotFocused_ && ImGui::GetIO().NavVisible)
        ImGui::TextWrapped("Arrows inspect   Shift+arrows select time   Space pins   Z zooms   Tab moves focus");
    ImGui::End();
}
} // namespace procglass
