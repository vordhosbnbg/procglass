#include "app/SettingsDialog.hpp"
#include "app/Typography.hpp"
#include <algorithm>
#include <array>
#include <imgui_internal.h>

namespace procglass {
namespace {
void drawGear(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const float r = size * .26f;
    constexpr float diagonal = .707107f;
    constexpr std::array<ImVec2, 8> teeth{{{1, 0},
                                           {diagonal, diagonal},
                                           {0, 1},
                                           {-diagonal, diagonal},
                                           {-1, 0},
                                           {-diagonal, -diagonal},
                                           {0, -1},
                                           {diagonal, -diagonal}}};
    for (const auto d : teeth)
        draw->AddLine({center.x + .8f * r * d.x, center.y + .8f * r * d.y},
                      {center.x + 1.35f * r * d.x, center.y + 1.35f * r * d.y}, color, .45f * r);
    draw->AddCircle(center, r * .78f, color, 24, .65f * r);
}
} // namespace
void SettingsDialog::draw(ImVec2 buttonPosition, Appearance& appearance, double now) {
    const auto resume = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(buttonPosition);
    const auto size = ImGui::GetFrameHeight();
    if (returnFocus_)
        ImGui::SetKeyboardFocusHere();
    if (ImGui::InvisibleButton("Settings", {size, size}, ImGuiButtonFlags_EnableNav))
        ImGui::OpenPopup("Settings###Settings dialog");
    if (returnFocus_) {
        ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
        returnFocus_ = false;
    }
    buttonFocused_ = ImGui::IsItemFocused();
    const auto highlight = static_cast<float>(gearHighlight_.approach(
        ImGui::IsItemActive() ? 2 : int(ImGui::IsItemHovered()), now, appearance.animateTransitions));
    if (highlight > 0) {
        const auto hover = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        const auto active = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
        const auto mix = std::max(0.f, highlight - 1.f);
        const ImVec4 fill{std::lerp(hover.x, active.x, mix), std::lerp(hover.y, active.y, mix),
                          std::lerp(hover.z, active.z, mix),
                          std::lerp(hover.w, active.w, mix) * std::min(1.f, highlight)};
        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                  ImGui::GetColorU32(fill), ImGui::GetStyle().FrameRounding);
    }
    drawGear({buttonPosition.x + size / 2, buttonPosition.y + size / 2}, size, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetItemTooltip("Settings");
    ImGui::SetCursorScreenPos({resume.x, std::max(resume.y, ImGui::GetCursorScreenPos().y)});

    const auto* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    // Keep the slider track stable under the pointer while fonts and padding change.
    ImGui::SetNextWindowSize(
        {std::min(screen->WorkSize.x, 340.f * appearance.scale() * appearance.uiPercent() / 100.f), 0},
        ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints({0, 0}, screen->WorkSize);
    open_ = ImGui::BeginPopupModal("Settings###Settings dialog", nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoTitleBar);
    if (!open_) {
        closing_ = false;
        opacity_.snap(0);
        return;
    }
    auto* vertices = &ImGui::GetWindowDrawList()->VtxBuffer;
    const auto closeSize = std::max(ImGui::GetFrameHeight(), ImGui::GetFontSize() * 1.65f);
    const auto closeX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - closeSize;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Settings");
    ImGui::SameLine(closeX);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
    if (ImGui::Button("×###Close settings", {closeSize, closeSize}))
        closing_ = true;
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("Close settings");
    ImGui::Separator();
    constexpr const char* themes[]{"System", "Light", "Dark"};
    auto choice = static_cast<int>(appearance.choice());
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 2, ImGui::GetContentRegionAvail().x -
                                                                   ImGui::CalcTextSize("Theme").x -
                                                                   ImGui::GetStyle().ItemInnerSpacing.x));
    if (ImGui::Combo("Theme", &choice, themes, 3))
        appearance.choose(static_cast<ThemeChoice>(choice));
    auto slider = [](const char* label, int& value) {
        ImGui::TextUnformatted(label);
        ImGui::PushID(label);
        ImGui::SetNextItemWidth(-1);
        ValueFont values;
        ImGui::SliderInt("##Percent", &value, Appearance::minimumPercent, Appearance::maximumPercent, "%d%%",
                         ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopID();
    };
    int ui = appearance.uiPercent(), font = appearance.fontPercent();
    slider("UI scale", ui);
    slider("Font scale", font);
    appearance.setScales(ui, font);
    ImGui::Checkbox("Animate transitions", &appearance.animateTransitions);
    ImGui::TextUnformatted("Hardware sampling interval");
    {
        ValueFont values;
        int step = samplingInterval_.step();
        const auto valueWidth = ImGui::CalcTextSize("10.0 s").x;
        ImGui::SetNextItemWidth(std::max(ImGui::GetFrameHeight(), ImGui::GetContentRegionAvail().x -
                                                                      ImGui::GetStyle().ItemSpacing.x - valueWidth));
        if (ImGui::SliderInt("##Hardware sampling interval", &step, SamplingInterval::firstStep,
                             SamplingInterval::lastStep, "", ImGuiSliderFlags_NoInput))
            samplingInterval_ = SamplingInterval{step};
        ImGui::SetItemTooltip("Applies to hardware charts and the tray. Workload scans run every four seconds.");
        ImGui::SameLine();
        ImGui::Text("%.1f s", samplingInterval_.duration().count() / 1000.);
    }
    ImGui::Checkbox("Stack CPU by core", &stackCpuByCore_);
    if (ImGui::IsWindowFocused() && ImGui::Shortcut(ImGuiKey_Escape)) {
        closing_ = true;
    }
    const float alpha = opacity_.approach(closing_ ? 0. : 1., now, appearance.animateTransitions);
    // Include the modal frame and background generated by BeginPopupModal.
    if (alpha < 1.f)
        for (auto& vertex : *vertices) {
            const auto opacity = static_cast<unsigned>((vertex.col >> IM_COL32_A_SHIFT) * alpha);
            vertex.col = (vertex.col & ~IM_COL32_A_MASK) | (opacity << IM_COL32_A_SHIFT);
        }
    ImGui::GetCurrentContext()->DimBgRatio = alpha;
    if (closing_ && alpha == 0.f) {
        ImGui::CloseCurrentPopup();
        open_ = false;
        returnFocus_ = true;
    }
    ImGui::EndPopup();
}
} // namespace procglass
