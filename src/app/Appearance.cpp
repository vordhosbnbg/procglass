#include "app/Appearance.hpp"
#include <algorithm>
#include <cmath>

namespace procglass {
namespace {
constexpr PlotPalette dark{IM_COL32(23, 31, 34, 255),    IM_COL32(58, 70, 72, 255),    IM_COL32(84, 84, 72, 255),
                           IM_COL32(133, 220, 207, 255), IM_COL32(156, 179, 250, 255), IM_COL32(246, 184, 107, 255),
                           IM_COL32(224, 175, 89, 52),   IM_COL32(244, 196, 118, 255), IM_COL32(131, 194, 255, 255)};
constexpr PlotPalette lightTheme{
    IM_COL32(234, 241, 241, 255), IM_COL32(187, 203, 204, 255), IM_COL32(153, 154, 139, 255),
    IM_COL32(0, 100, 92, 255),    IM_COL32(62, 72, 151, 255),   IM_COL32(136, 66, 8, 255),
    IM_COL32(173, 96, 10, 43),    IM_COL32(138, 68, 6, 255),    IM_COL32(14, 79, 159, 255)};
} // namespace
void Appearance::setDesktop(bool light, float logicalScale) {
    const bool previous = this->light();
    systemLight_ = light;
    const auto scale = std::isfinite(logicalScale) && logicalScale > 0 ? std::clamp(logicalScale, .5f, 4.f) : scale_;
    dirty_ |= previous != this->light() || scale_ != scale;
    scale_ = scale;
}
void Appearance::setScales(int ui, int font) {
    ui = std::clamp(ui, minimumPercent, maximumPercent);
    font = std::clamp(font, minimumPercent, maximumPercent);
    dirty_ |= ui != uiPercent_ || font != fontPercent_;
    uiPercent_ = ui;
    fontPercent_ = font;
}
void Appearance::choose(ThemeChoice value) {
    const bool previous = light();
    choice_ = value;
    dirty_ |= previous != light();
}
const PlotPalette& Appearance::palette() const {
    return appliedLight_ ? lightTheme : dark;
}
void Appearance::apply(bool freshContext) {
    if (!dirty_ && !freshContext)
        return;
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle{};
    appliedLight_ = light();
    if (appliedLight_)
        ImGui::StyleColorsLight();
    else
        ImGui::StyleColorsDark();
    style.FontSizeBase = 15.f;
    style.ScaleAllSizes(scale_ * uiPercent_ / 100.f);
    style.FontScaleMain = uiPercent_ * fontPercent_ / 10000.f;
    style.FontScaleDpi = scale_;
    style.Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(palette().focus);
    style.Colors[ImGuiCol_TextDisabled] =
        ImGui::ColorConvertU32ToFloat4(appliedLight_ ? IM_COL32(76, 88, 91, 255) : IM_COL32(164, 178, 180, 255));
    dirty_ = false;
}
} // namespace procglass
