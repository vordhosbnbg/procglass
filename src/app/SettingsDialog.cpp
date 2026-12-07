#include "app/SettingsDialog.hpp"
#include "app/Typography.hpp"
#include <algorithm>
#include <array>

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
void SettingsDialog::draw(ImVec2 buttonPosition, Appearance& appearance) {
    const auto resume = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(buttonPosition);
    const auto size = ImGui::GetFrameHeight();
    if (returnFocus_) {
        ImGui::SetKeyboardFocusHere();
        returnFocus_ = false;
    }
    if (ImGui::InvisibleButton("Settings", {size, size}, ImGuiButtonFlags_EnableNav))
        ImGui::OpenPopup("Settings###Settings dialog");
    buttonFocused_ = ImGui::IsItemFocused();
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
            ImGui::GetColorU32(ImGui::IsItemActive() ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered),
            ImGui::GetStyle().FrameRounding);
    drawGear({buttonPosition.x + size / 2, buttonPosition.y + size / 2}, size, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetItemTooltip("Settings");
    ImGui::SetCursorScreenPos({resume.x, std::max(resume.y, ImGui::GetCursorScreenPos().y)});

    const auto* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    // Keep the slider track stable under the pointer while fonts and padding change.
    ImGui::SetNextWindowSize({std::min(screen->WorkSize.x, 340.f * appearance.scale()), 0}, ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints({0, 0}, screen->WorkSize);
    open_ = ImGui::BeginPopupModal("Settings###Settings dialog", nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove);
    if (!open_)
        return;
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
    if (ImGui::Button("Close") || (ImGui::IsWindowFocused() && ImGui::Shortcut(ImGuiKey_Escape))) {
        ImGui::CloseCurrentPopup();
        open_ = false;
        returnFocus_ = true;
    }
    ImGui::EndPopup();
}
} // namespace procglass
