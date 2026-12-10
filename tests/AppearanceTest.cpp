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
double contrast(ImU32 first, ImU32 second) {
    const auto a = luminance(first), b = luminance(second);
    return (std::max(a, b) + .05) / (std::min(a, b) + .05);
}
bool legible(const PlotPalette& p) {
    const auto canvas = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_WindowBg]);
    const auto trace = [&](ImU32 color) {
        return contrast(color, p.background) >= 4.5 && contrast(color, canvas) >= 4.5;
    };
    for (const auto& pair : p.graphs)
        if (!trace(pair.primary) || !trace(pair.secondary))
            return false;
    for (auto color : {p.pressure, p.temperature, p.accent})
        if (!trace(color))
            return false;
    return contrast(p.focus, p.background) >= 3 && contrast(p.selectionEdge, p.background) >= 3;
}
bool recognizable(const PlotPalette& palette) {
    struct HueRange {
        Resource resource;
        float min, max;
    };
    constexpr std::array ranges{HueRange{Resource::cpu, 38, 63}, HueRange{Resource::memory, 199, 236},
                                HueRange{Resource::gpu, 85, 145}, HueRange{Resource::vram, 160, 191},
                                HueRange{Resource::disk, 242, 295}};
    for (const auto& range : ranges) {
        const auto color = ImGui::ColorConvertU32ToFloat4(palette.series(range.resource).primary);
        float hue{}, saturation{}, value{};
        ImGui::ColorConvertRGBtoHSV(color.x, color.y, color.z, hue, saturation, value);
        if (360.f * hue < range.min || 360.f * hue > range.max || saturation < .35f)
            return false;
    }
    return true;
}
bool textContrast() {
    const auto& style = ImGui::GetStyle();
    for (auto surface : {ImGuiCol_WindowBg, ImGuiCol_PopupBg, ImGuiCol_FrameBg, ImGuiCol_TitleBgActive, ImGuiCol_Header,
                         ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive,
                         ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive, ImGuiCol_CheckboxSelectedBg}) {
        const auto bg = ImGui::ColorConvertFloat4ToU32(style.Colors[surface]);
        for (auto text : {ImGuiCol_Text, ImGuiCol_TextDisabled}) {
            const auto ink = ImGui::ColorConvertFloat4ToU32(style.Colors[text]);
            if (contrast(bg, ink) < 4.5)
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
    if (!appearance.light() || !legible(appearance.palette()) || !recognizable(appearance.palette()) ||
        !textContrast() || ImGui::GetStyle().FontScaleDpi != 1.5f)
        return 1;
    appearance.setDesktop(true, 0.f);
    if (appearance.scale() != 1.5f || appearance.pending())
        return 1;
    appearance.choose(ThemeChoice::dark);
    appearance.apply();
    if (appearance.light() || !legible(appearance.palette()) || !recognizable(appearance.palette()) ||
        !textContrast() || appearance.palette().background == bright || ImGui::GetStyle().FramePadding.y != padding.y)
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
