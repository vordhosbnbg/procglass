#include "app/CpuTimeline.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace procglass {
using namespace std::chrono_literals;

void CpuTimeline::prepareBars(const CpuHistory& history, Milliseconds end, TimeRange range) {
    if (end == cachedEnd_ && range.begin == cachedRange_.begin && range.end == cachedRange_.end)
        return;
    bars_.clear();
    bars_.reserve(300);
    const auto width = static_cast<float>((range.end - range.begin).count());
    for (const auto segment : history.intervals()) {
        for (const auto& interval : segment) {
            const auto left = std::max(range.begin, interval.begin);
            const auto right = std::min(range.end, interval.end);
            if (left < right)
                bars_.push_back({(left - range.begin).count() / width, (right - range.begin).count() / width,
                                 static_cast<float>(interval.busyFraction)});
        }
    }
    cachedEnd_ = end;
    cachedRange_ = range;
}

void CpuTimeline::draw(const CpuHistory& history, Milliseconds end) {
    const auto oldest = std::max(0ms, end - 5min);
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("CPU history", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::TextUnformatted("CPU");
    ImGui::SameLine();
    ImGui::TextDisabled("machine total");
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
    ImGui::Spacing();
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.0f, ImGui::GetContentRegionAvail().x),
                      std::max(20.0f, ImGui::GetContentRegionAvail().y - 3 * ImGui::GetFrameHeightWithSpacing())};
    ImGui::InvisibleButton("CPU samples", size, ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const auto wheel = ImGui::GetIO().MouseWheel;
    if (hovered && !dragging_ && wheel != 0)
        view_.pan(Milliseconds{static_cast<Milliseconds::rep>(-wheel * view_.duration().count() / 5)}, end, oldest);
    const auto range = view_.visibleRange(end, oldest);
    const auto xAt = [&](Milliseconds t) {
        return origin.x + size.x * static_cast<float>((t - range.begin).count()) / view_.duration().count();
    };
    const float relative = std::clamp((ImGui::GetIO().MousePos.x - origin.x) / size.x, 0.f, 1.f);
    const auto pointerTime =
        range.begin + Milliseconds{std::min(view_.duration().count() - 1,
                                            static_cast<Milliseconds::rep>(relative * view_.duration().count()))};
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging_ = true;
        cursor_ = pointerTime;
        view_.pin(cursor_, range.end);
    }
    if (dragging_) {
        cursor_ = pointerTime;
        view_.extend(cursor_);
        dragging_ = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }
    if (ImGui::IsItemFocused()) {
        int step = 0;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
            step = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
            step = 1;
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
    prepareBars(history, end, range);
    auto* draw = ImGui::GetWindowDrawList();
    const float bottom = origin.y + size.y;
    draw->AddRectFilled(origin, {origin.x + size.x, bottom}, IM_COL32(23, 31, 34, 255));
    for (auto bar : bars_) {
        const float left = origin.x + bar.left * size.x, right = origin.x + bar.right * size.x,
                    top = bottom - 1 - bar.level * (size.y - 1);
        draw->AddRectFilled({left, top}, {right, bottom}, IM_COL32(44, 100, 101, 255));
        draw->AddLine({left, top}, {right, top}, IM_COL32(133, 220, 207, 255));
    }
    if (hovered)
        draw->AddLine({xAt(pointerTime), origin.y}, {xAt(pointerTime), bottom},
                      ImGui::GetColorU32(ImGuiCol_TextDisabled));
    const auto selected = view_.selection();
    if (selected) {
        const auto [first, last] = *selected;
        draw->PushClipRect(origin, {origin.x + size.x, bottom}, true);
        draw->AddRectFilled({xAt(first), origin.y}, {xAt(last), bottom}, IM_COL32(224, 175, 89, 52));
        draw->AddLine({xAt(first), origin.y}, {xAt(first), bottom}, IM_COL32(244, 196, 118, 255));
        draw->PopClipRect();
    }
    ImGui::TextDisabled("%.1f to %.1f s since capture", range.begin.count() / 1000.0, range.end.count() / 1000.0);
    if (selected) {
        const auto [first, last] = *selected;
        const auto until = first == last ? first + 1ms : last;
        if (until <= 0ms)
            ImGui::TextUnformatted("Selection precedes capture");
        else if (until <= oldest && oldest > 0ms)
            ImGui::TextUnformatted("Selection outside retained history");
        else {
            const auto s = history.summarize(first, until);
            if (s.meanBusyFraction)
                ImGui::Text("CPU %.1f%%   |   %.3f s covered", 100 * *s.meanBusyFraction, s.covered.count() / 1000.0);
            else
                ImGui::TextUnformatted("No CPU observation in selection");
            ImGui::SameLine();
            ImGui::TextDisabled("at %.3f s   /   duration %.3f s", first.count() / 1000.0,
                                (last - first).count() / 1000.0);
        }
        if (ImGui::SmallButton("Clear selection"))
            view_.clearSelection();
    } else
        ImGui::TextDisabled("Click to pin, drag to select, or scroll to earlier history.");
    if (hovered && !dragging_) {
        const auto s = history.summarize(pointerTime, pointerTime + 1ms);
        if (s.meanBusyFraction)
            ImGui::SetTooltip("%.3f s   CPU %.1f%%", pointerTime.count() / 1000.0, 100 * *s.meanBusyFraction);
        else
            ImGui::SetTooltip("%.3f s   No observation", pointerTime.count() / 1000.0);
    }
    ImGui::End();
}
} // namespace procglass
