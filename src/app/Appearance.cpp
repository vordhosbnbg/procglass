#include "app/Appearance.hpp"
#include <algorithm>
#include <array>
#include <bit>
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
    return colors_;
}
void Appearance::apply(bool freshContext, double now) {
    if (!dirty_ && !freshContext && !moving())
        return;
    const bool ease = animateTransitions && !freshContext;
    const float theme = themeMix_.approach(light(), now, ease);
    const float layout = layoutScale_.approach(scale_ * uiPercent_ / 100.f, now, ease);
    const float fontScale = textScale_.approach(uiPercent_ * fontPercent_ / 10000.f, now, ease);
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle{};
    style.FontSizeBase = 15.f;
    style.ScaleAllSizes(layout);
    style.FontScaleMain = fontScale;
    style.FontScaleDpi = scale_;
    static const auto themes = [] {
        std::array<ImGuiStyle, 2> result;
        ImGui::StyleColorsDark(&result[0]);
        ImGui::StyleColorsLight(&result[1]);
        result[0].Colors[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(IM_COL32(164, 178, 180, 255));
        result[1].Colors[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(IM_COL32(76, 88, 91, 255));
        result[0].Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(dark.focus);
        result[1].Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(lightTheme.focus);
        return result;
    }();
    const auto mix = [theme](ImVec4 a, ImVec4 b) {
        return ImVec4{std::lerp(a.x, b.x, theme), std::lerp(a.y, b.y, theme), std::lerp(a.z, b.z, theme),
                      std::lerp(a.w, b.w, theme)};
    };
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        style.Colors[i] = mix(themes[0].Colors[i], themes[1].Colors[i]);
    using Channels = std::array<ImU32, 9>;
    constexpr auto darkColors = std::bit_cast<Channels>(dark), lightColors = std::bit_cast<Channels>(lightTheme);
    Channels blended;
    for (size_t i = 0; i < blended.size(); ++i)
        blended[i] = ImGui::ColorConvertFloat4ToU32(
            mix(ImGui::ColorConvertU32ToFloat4(darkColors[i]), ImGui::ColorConvertU32ToFloat4(lightColors[i])));
    colors_ = std::bit_cast<PlotPalette>(blended);
    dirty_ = false;
}
} // namespace procglass
