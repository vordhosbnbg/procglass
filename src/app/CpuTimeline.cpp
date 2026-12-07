#include "app/CpuTimeline.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace procglass {
void CpuTimeline::draw(const CpuHistory& history, Milliseconds end) {
    using namespace std::chrono_literals;
    constexpr Milliseconds duration = 30s;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::Begin("CPU history", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted("CPU history");
    ImGui::SameLine();
    ImGui::TextDisabled("30 seconds  /  machine total");
    ImGui::Spacing();
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.0f, ImGui::GetContentRegionAvail().x),
                      std::max(32.0f, ImGui::GetContentRegionAvail().y - 2 * ImGui::GetFrameHeightWithSpacing())};
    ImGui::InvisibleButton("CPU samples", size);
    const bool hovered = ImGui::IsItemHovered();
    const auto displayEnd = dragging_ ? dragEnd_ : end;
    const auto begin = displayEnd - duration;
    const auto xAt = [&](Milliseconds t) {
        return origin.x + size.x * static_cast<float>(t.count() - begin.count()) / duration.count();
    };
    const float relative = std::clamp((ImGui::GetIO().MousePos.x - origin.x) / size.x, 0.f, 1.f);
    const auto cursor = begin + Milliseconds{std::min(duration.count() - 1,
                                                      static_cast<Milliseconds::rep>(relative * duration.count()))};
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging_ = true;
        dragEnd_ = displayEnd;
        anchor_ = focus_ = cursor;
    }
    if (dragging_) {
        focus_ = cursor;
        dragging_ = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }
    auto* draw = ImGui::GetWindowDrawList();
    const float bottom = origin.y + size.y;
    draw->AddRectFilled(origin, {origin.x + size.x, bottom}, IM_COL32(23, 31, 34, 255));
    for (const auto segment : history.intervals()) {
        for (const auto& interval : segment) {
            const auto left = std::max(begin, interval.begin);
            const auto right = std::min(displayEnd, interval.end);
            if (left >= right)
                continue;
            const float top = bottom - 1 - static_cast<float>(interval.busyFraction) * (size.y - 1);
            draw->AddRectFilled({xAt(left), top}, {xAt(right), bottom}, IM_COL32(44, 100, 101, 255));
            draw->AddLine({xAt(left), top}, {xAt(right), top}, IM_COL32(133, 220, 207, 255));
        }
    }
    if (anchor_) {
        const auto first = std::min(*anchor_, focus_), last = std::max(*anchor_, focus_);
        draw->PushClipRect(origin, {origin.x + size.x, bottom}, true);
        draw->AddRectFilled({xAt(first), origin.y}, {xAt(last), bottom}, IM_COL32(224, 175, 89, 52));
        draw->AddLine({xAt(first), origin.y}, {xAt(first), bottom}, IM_COL32(244, 196, 118, 255));
        draw->PopClipRect();
        const auto segments = history.intervals();
        if (!segments[0].empty() && last < segments[0].front().begin)
            ImGui::TextUnformatted("Selection outside retained history");
        else {
            const auto s = history.summarize(first, first == last ? first + 1ms : last);
            if (s.meanBusyFraction)
                ImGui::Text("CPU %.1f%%   |   %.3f s covered", 100 * *s.meanBusyFraction, s.covered.count() / 1000.0);
            else
                ImGui::TextUnformatted("No CPU observation in selection");
            ImGui::SameLine();
            ImGui::TextDisabled("at %.3f s   /   duration %.3f s", first.count() / 1000.0,
                                (last - first).count() / 1000.0);
        }
        if (ImGui::SmallButton("Clear selection"))
            anchor_.reset();
    } else
        ImGui::TextDisabled("Click to pin a sample or drag to inspect an interval.");
    if (hovered && !dragging_) {
        const auto s = history.summarize(cursor, cursor + 1ms);
        if (s.meanBusyFraction)
            ImGui::SetTooltip("%.3f s   CPU %.1f%%", cursor.count() / 1000.0, 100 * *s.meanBusyFraction);
        else
            ImGui::SetTooltip("%.3f s   No observation", cursor.count() / 1000.0);
    }
    ImGui::End();
}
} // namespace procglass
