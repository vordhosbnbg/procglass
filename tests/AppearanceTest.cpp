#include "app/Appearance.hpp"
#include <algorithm>
#include <cmath>

using namespace procglass;
namespace {
double luminance(ImU32 color) {
    auto channel = [&](unsigned shift) {
        const auto v = ((color >> shift) & 255) / 255.;
        return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
    };
    return .2126 * channel(IM_COL32_R_SHIFT) + .7152 * channel(IM_COL32_G_SHIFT) + .0722 * channel(IM_COL32_B_SHIFT);
}
bool legible(const PlotPalette& p) {
    const auto bg = luminance(p.background);
    for (const auto col : {p.primary, p.secondary, p.pressure, p.selectionEdge, p.focus}) {
        const auto fg = luminance(col);
        if ((std::max(fg, bg) + .05) / (std::min(fg, bg) + .05) < 3)
            return false;
    }
    return true;
}
bool textContrast() {
    const auto& style = ImGui::GetStyle();
    for (auto surface : {ImGuiCol_WindowBg, ImGuiCol_PopupBg, ImGuiCol_FrameBg, ImGuiCol_TitleBgActive, ImGuiCol_Header,
                         ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive,
                         ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive, ImGuiCol_CheckboxSelectedBg}) {
        const auto bg = luminance(ImGui::ColorConvertFloat4ToU32(style.Colors[surface]));
        for (auto text : {ImGuiCol_Text, ImGuiCol_TextDisabled}) {
            const auto ink = luminance(ImGui::ColorConvertFloat4ToU32(style.Colors[text]));
            if ((std::max(bg, ink) + .05) / (std::min(bg, ink) + .05) < 4.5)
                return false;
        }
    }
    return true;
}
} // namespace
int main() {
    ImGui::CreateContext();
    Appearance appearance;
    appearance.animateTransitions = false;
    appearance.setDesktop(true, 1.5f);
    appearance.apply(true);
    const auto bright = appearance.palette().background;
    const auto padding = ImGui::GetStyle().FramePadding;
    if (!appearance.light() || !legible(appearance.palette()) || !textContrast() ||
        ImGui::GetStyle().FontScaleDpi != 1.5f)
        return 1;
    appearance.setDesktop(true, 0.f);
    if (appearance.scale() != 1.5f || appearance.pending())
        return 1;
    appearance.choose(ThemeChoice::dark);
    appearance.apply();
    if (appearance.light() || !legible(appearance.palette()) || !textContrast() ||
        appearance.palette().background == bright || ImGui::GetStyle().FramePadding.y != padding.y)
        return 1;
    appearance.setDesktop(false, 1.f);
    appearance.setDesktop(true, 1.f);
    appearance.apply();
    if (appearance.light() || ImGui::GetStyle().FontScaleDpi != 1.f)
        return 1;
    appearance.choose(ThemeChoice::system);
    appearance.apply();
    if (!appearance.light() || appearance.palette().background != bright || appearance.pending())
        return 1;
    appearance.setDesktop(false, 1.5f);
    appearance.setScales(125, 120);
    appearance.apply();
    const auto& style = ImGui::GetStyle();
    if (std::abs(style.FontScaleMain * style.FontScaleDpi - 2.25f) > .001f ||
        style.WindowPadding.x != std::trunc(16.f * 1.5f * 1.25f))
        return 1;
    const auto spacing = style.WindowPadding.x;
    appearance.setScales(125, 100);
    appearance.apply();
    if (style.WindowPadding.x != spacing || style.FontScaleMain != 1.25f)
        return 1;
    appearance.setScales(100, 100);
    appearance.apply(true);
    if (style.WindowPadding.x != 16.f * 1.5f || style.FontScaleMain != 1.f)
        return 1;
    Appearance motion;
    if (!motion.animateTransitions)
        return 1;
    motion.apply(true, 5.);
    const auto dark = motion.palette().background;
    motion.choose(ThemeChoice::light);
    motion.apply(false, 5.);
    if (!motion.moving() || motion.palette().background != dark)
        return 1;
    motion.apply(false, 5.04);
    const auto middle = motion.palette().background;
    if (middle == dark || middle == bright)
        return 1;
    motion.choose(ThemeChoice::dark);
    motion.apply(false, 5.04);
    if (motion.palette().background != middle)
        return 1;
    motion.animateTransitions = false;
    motion.apply(false, 5.05);
    if (motion.moving() || motion.palette().background != dark)
        return 1;
    ImGui::DestroyContext();
}
