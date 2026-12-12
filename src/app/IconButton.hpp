#pragma once
#include "app/Easing.hpp"
#include <algorithm>
#include <imgui.h>

namespace procglass {
// Draw in logical units so the same control works at desktop and user-selected UI scales.
inline bool iconButton(const char* label, ImVec2 size, bool selected, void (*glyph)(ImVec2, float, ImU32),
                       EasedValue* hover = nullptr, double now = 0, bool animate = false) {
    const bool clicked = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImVec2 center{(min.x + max.x) * .5f, (min.y + max.y) * .5f};
    const float side = std::min(size.x, size.y);
    const float radius = std::min(ImGui::GetStyle().FrameRounding, side * .2f);
    auto* draw = ImGui::GetWindowDrawList();
    if (selected)
        draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Header), radius);
    const bool over = ImGui::IsItemHovered() || ImGui::IsItemActive();
    const float highlight = hover ? static_cast<float>(hover->approach(over, now, animate)) : float(over);
    if (highlight > 0) {
        const auto color = ImGui::IsItemActive() ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered;
        draw->AddRectFilled(min, max, ImGui::GetColorU32(color, highlight), radius);
    }
    glyph(center, side, ImGui::GetColorU32(selected ? ImGuiCol_CheckMark : ImGuiCol_Text));
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
        draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_NavCursor), radius, std::max(1.f, side / 18));
    return clicked;
}
} // namespace procglass
