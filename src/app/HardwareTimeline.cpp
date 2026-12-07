#include "app/HardwareTimeline.hpp"
#include "app/MetricFormat.hpp"
#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace procglass {
using namespace std::chrono_literals;
namespace {
constexpr auto primary = IM_COL32(133, 220, 207, 255);
constexpr auto secondary = IM_COL32(156, 179, 250, 255);
constexpr auto pressure = IM_COL32(246, 184, 107, 255);
constexpr auto plotBackground = IM_COL32(23, 31, 34, 255);
constexpr auto absent = Metric::count;
struct Row {
    const char* name;
    const char* firstLabel;
    const char* secondLabel;
    Metric first, second, stall;
    Unit unit;
};
constexpr std::array<Row, 4> rows{
    {{"CPU", "Busy", "", Metric::cpu, absent, Metric::cpuStall, Unit::percent},
     {"Memory", "Available", "Anon resident", Metric::available, Metric::residentAnon, Metric::memoryStall,
      Unit::bytes},
     {"Disk", "Read", "Write", Metric::diskRead, Metric::diskWrite, Metric::ioStall, Unit::bytesPerSecond},
     {"Network", "Receive", "Transmit", Metric::receive, Metric::transmit, absent, Unit::bytesPerSecond}}};

double axisLimit(const HardwarePlot& plot, const Row& row) {
    if (row.unit == Unit::percent)
        return 1;
    if (row.unit == Unit::bytes)
        return plot.peak(Metric::ramTotal);
    const auto peak = std::fmax(plot.peak(row.first), plot.peak(row.second));
    return std::isfinite(peak) ? std::exp2(std::ceil(std::log2(std::max(1.0, peak)))) : noReading;
}

void paintSeries(const HardwarePlot& plot, Metric metric, double limit, ImVec2 origin, float width, float height,
                 ImU32 color, bool filled) {
    if (!std::isfinite(limit) || limit <= 0)
        return;
    auto* draw = ImGui::GetWindowDrawList();
    const float step = width / plot.columns(), bottom = origin.y + height;
    unsigned previousEnd = 0;
    float previousY = noReading;
    for (const auto& span : plot.spans(metric)) {
        const float left = origin.x + step * span.first, right = origin.x + step * span.past;
        const float y = bottom - 1 - std::clamp(span.peak / limit, 0.0, 1.0) * (height - 1);
        if (filled)
            draw->AddRectFilled({left, y}, {right, bottom}, (color & 0x00ffffff) | (64u << 24));
        if (previousEnd == span.first && std::isfinite(previousY))
            draw->AddLine({left, previousY}, {left, y}, color, 1.3f);
        draw->AddLine({left, y}, {right, y}, color, 1.3f);
        previousY = y;
        previousEnd = span.past;
    }
}
} // namespace

void HardwareTimeline::draw(const HardwareHistory& history, Milliseconds end, const DeviceNames& devices,
                            const WorkloadHistory* workloads) {
    const auto oldest = std::max(0ms, end - 5min);
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("Hardware history", nullptr,
                 (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse) |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted("Hardware history");
    ImGui::SameLine();
    if (ImGui::RadioButton("30 s", view_.duration() == 30s))
        view_.setDuration(30s);
    ImGui::SameLine();
    if (ImGui::RadioButton("5 min", view_.duration() == 5min))
        view_.setDuration(5min);
    if (!view_.following()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Follow live"))
            view_.follow();
    }
    const auto origin = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetTextLineHeight();
    const float inspectorLines = contributors_.detailOpen() && inspection_ == Inspection::contributors ? 28.f : 16.f;
    const float rowHeight = std::max(
        line * 3.9f,
        (ImGui::GetContentRegionAvail().y - (view_.selection() ? inspectorLines : 4.5f) * line - 12) / rows.size());
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float bottom = origin.y + rows.size() * rowHeight;
    ImGui::InvisibleButton("Hardware samples", {width, bottom - origin.y}, ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const auto mouse = ImGui::GetIO().MousePos;
    const auto wheel = ImGui::GetIO().MouseWheel;
    if (hovered)
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (hovered && !dragging_ && wheel != 0)
        view_.pan(Milliseconds{static_cast<Milliseconds::rep>(-wheel * view_.duration().count() / 5)}, end, oldest);
    const auto range = view_.visibleRange(end, oldest);
    const auto xAt = [&](Milliseconds t) {
        return origin.x + width * (t - range.begin).count() / view_.duration().count();
    };
    const float relative = std::clamp((mouse.x - origin.x) / width, 0.f, 1.f);
    const auto pointerTime =
        range.begin + Milliseconds{std::min(view_.duration().count() - 1,
                                            static_cast<Milliseconds::rep>(relative * view_.duration().count()))};
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int row = std::clamp(static_cast<int>((mouse.y - origin.y) / rowHeight), 0, 3);
        focus_ = static_cast<Resource>(row);
        if (mouse.y >= origin.y + row * rowHeight + line * 2) {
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
    if (ImGui::IsItemFocused()) {
        const int resourceStep =
            int(ImGui::IsKeyPressed(ImGuiKey_DownArrow)) - int(ImGui::IsKeyPressed(ImGuiKey_UpArrow));
        if (resourceStep)
            focus_ = static_cast<Resource>(std::clamp(static_cast<int>(focus_) + resourceStep, 0, 3));
        const int step = int(ImGui::IsKeyPressed(ImGuiKey_RightArrow)) - int(ImGui::IsKeyPressed(ImGuiKey_LeftArrow));
        if (step) {
            if (!view_.selection())
                cursor_ = range.end - 1ms;
            cursor_ = std::clamp(cursor_ + step * 1s, std::max(oldest, range.begin), std::max(oldest, range.end - 1ms));
            if (ImGui::GetIO().KeyShift && view_.selection())
                view_.extend(cursor_);
            else
                view_.pin(cursor_, range.end);
        }
    }
    plot_.prepare(history, end, range, static_cast<int>(std::ceil(width * ImGui::GetIO().DisplayFramebufferScale.x)));
    const auto selected = view_.selection();
    const auto inspected = hovered ? pointerTime : (selected ? cursor_ : range.end - 1ms);
    const auto* observation = history.at(inspected);
    std::optional<Milliseconds> hover;
    if (hovered)
        hover = pointerTime;
    auto paintRows = [&](Milliseconds time) {
        const auto* sample = history.at(time);
        const auto paintedSelection = view_.selection();
        const auto value = [&](Metric m) { return sample ? sample->measured[m] : noReading; };
        auto* draw = ImGui::GetWindowDrawList();
        const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
        const auto muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        for (unsigned i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            const float top = origin.y + i * rowHeight;
            const auto limit = axisLimit(plot_, row);
            const auto maxLabel = formatValue(limit, row.unit);
            const auto source = row.first == Metric::diskRead  ? devices.disk.c_str()
                                : row.first == Metric::receive ? devices.network.c_str()
                                                               : "machine";
            char heading[384];
            std::snprintf(heading, sizeof heading, "%s   %s", row.name, *source ? source : "no device");
            char axis[64];
            std::snprintf(axis, sizeof axis, "0 - %s", maxLabel.data());
            const auto maxWidth = ImGui::CalcTextSize(axis).x;
            draw->PushClipRect({origin.x, top}, {origin.x + width - maxWidth - 6, top + line}, true);
            draw->AddText({origin.x, top}, textColor, heading);
            draw->PopClipRect();
            draw->AddText({origin.x + width - maxWidth, top}, muted, axis);
            float legendX = origin.x;
            auto legend = [&](const char* name, Metric m, Unit unit, ImU32 color) {
                const auto formatted = formatValue(value(m), unit);
                char text[96];
                std::snprintf(text, sizeof text, "%s %s", name, formatted.data());
                draw->AddText({legendX, top + line}, color, text);
                legendX += ImGui::CalcTextSize(text).x + line;
            };
            legend(row.firstLabel, row.first, row.unit, primary);
            if (row.second != absent)
                legend(row.secondLabel, row.second, row.unit, secondary);
            if (row.stall != absent)
                legend("System stall", row.stall, Unit::percent, pressure);
            const float plotTop = top + line * 2 + 2, plotEnd = top + rowHeight - 5;
            const float band = row.stall == absent ? 0 : std::clamp(rowHeight * .15f, 6.f, 14.f);
            draw->AddRectFilled({origin.x, plotTop}, {origin.x + width, plotEnd}, plotBackground);
            const Milliseconds grid = view_.duration() <= 30s ? 5s : 60s;
            for (auto tick = (range.begin / grid) * grid; tick < range.end; tick += grid) {
                if (tick >= range.begin)
                    draw->AddLine({xAt(tick), plotTop}, {xAt(tick), plotEnd}, IM_COL32(57, 67, 68, 165));
            }
            paintSeries(plot_, row.first, limit, {origin.x, plotTop}, width, plotEnd - band - plotTop, primary, true);
            if (row.second != absent)
                paintSeries(plot_, row.second, limit, {origin.x, plotTop}, width, plotEnd - band - plotTop, secondary,
                            false);
            if (band) {
                draw->AddLine({origin.x, plotEnd - band}, {origin.x + width, plotEnd - band},
                              IM_COL32(75, 72, 60, 255));
                paintSeries(plot_, row.stall, 1, {origin.x, plotEnd - band + 1}, width, band - 1, pressure, true);
            }
            draw->PushClipRect({origin.x, plotTop}, {origin.x + width, plotEnd}, true);
            if (paintedSelection) {
                draw->AddRectFilled({xAt(paintedSelection->begin), plotTop}, {xAt(paintedSelection->end), plotEnd},
                                    IM_COL32(224, 175, 89, 52));
                draw->AddLine({xAt(paintedSelection->begin), plotTop}, {xAt(paintedSelection->begin), plotEnd},
                              IM_COL32(244, 196, 118, 255));
            }
            if (hover)
                draw->AddLine({xAt(*hover), plotTop}, {xAt(*hover), plotEnd}, textColor);
            draw->PopClipRect();
        }
    };
    ImGui::TextDisabled("%.1f to %.1f s since capture", range.begin.count() / 1000.0, range.end.count() / 1000.0);
    if (hovered || selected) {
        ImGui::SameLine();
        if (inspected < 0ms)
            ImGui::TextUnformatted("Before capture");
        else if (!observation)
            ImGui::Text("No observation at %.3f s", inspected.count() / 1000.0);
        else
            ImGui::Text(hovered ? "Inspect %.3f s" : "Pinned %.3f s", inspected.count() / 1000.0);
    }
    if (selected) {
        const char* resourceNames[]{"CPU", "Memory", "Disk", "Network"};
        int resourceIndex = static_cast<int>(focus_);
        ImGui::SetNextItemWidth(105);
        if (ImGui::Combo("##Inspected resource", &resourceIndex, resourceNames, 4))
            focus_ = static_cast<Resource>(resourceIndex);
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear selection"))
            view_.clearSelection();
        const bool point = selected->begin == selected->end;
        if (selected->end < 0ms || (!point && selected->end == 0ms))
            ImGui::TextUnformatted("Selection precedes capture");
        else if ((point ? selected->end < oldest : selected->end <= oldest) && oldest > 0ms)
            ImGui::TextUnformatted("Selection outside retained history");
        else if (!workloads)
            inspector_.draw(history, *selected, end, focus_);
        else {
            if (ImGui::RadioButton("Interval", inspection_ == Inspection::interval))
                inspection_ = Inspection::interval;
            ImGui::SameLine();
            if (ImGui::RadioButton("Contributors", inspection_ == Inspection::contributors))
                inspection_ = Inspection::contributors;
            ImGui::SameLine();
            if (ImGui::RadioButton("Observed workloads", inspection_ == Inspection::observed))
                inspection_ = Inspection::observed;
            if (inspection_ == Inspection::contributors) {
                if (const auto time = contributors_.draw(*workloads, history, end, *selected, range, cursor_, focus_,
                                                         dragging_, hover)) {
                    cursor_ = *time;
                    if (ImGui::GetIO().KeyShift)
                        view_.extend(cursor_);
                    else
                        view_.pin(cursor_, range.end);
                }
            } else if (inspection_ == Inspection::observed)
                workloadInspector_.draw(*workloads, *selected);
            else
                inspector_.draw(history, *selected, end, focus_);
        }
    } else
        ImGui::TextDisabled("Hover to inspect, drag to select, or scroll over the plots to look back.");
    paintRows(hover.value_or(selected ? cursor_ : range.end - 1ms));
    ImGui::End();
}
} // namespace procglass
