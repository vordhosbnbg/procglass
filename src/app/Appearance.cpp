#include "app/Appearance.hpp"
#include "app/ResourceColors.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace procglass {
namespace {
constexpr ImU32 rgb(unsigned value, unsigned alpha = 255) {
    return IM_COL32(value >> 16, (value >> 8) & 255, value & 255, alpha);
}
constexpr PlotPalette dark{
    .background = rgb(darkGraphColors.background),
    .grid = rgb(0x1a2028),
    .divider = rgb(0x303944),
    .accent = rgb(0x63d8c6),
    .pressure = rgb(0xee9457),
    .selectionFill = rgb(0x72bfb9, 49),
    .selectionEdge = rgb(0xccdfeb),
    .focus = rgb(0x90eee1),
    .temperature = rgb(0xd48f9d),
    .contributorFill = rgb(0xbbcada, 65),
    .graphs = {{
        {rgb(darkGraphColors.resources[0]), rgb(0xffe4a5)}, // CPU
        {rgb(darkGraphColors.resources[1]), rgb(0xabc8fa)}, // RAM
        {rgb(darkGraphColors.resources[2]), rgb(0xd8b9ff)}, // Disk
        {rgb(darkGraphColors.resources[3]), rgb(0xd2dae5)}, // Network
        {rgb(darkGraphColors.resources[4]), rgb(0xbce8a8)}, // GPU
        {rgb(darkGraphColors.resources[5]), rgb(0x9deee2)}, // VRAM
    }},
};
constexpr PlotPalette lightTheme{
    .background = rgb(lightGraphColors.background),
    .grid = rgb(0xdfe6ee),
    .divider = rgb(0xaab9c9),
    .accent = rgb(0x006d60),
    .pressure = rgb(0x98461b),
    .selectionFill = rgb(0x377b77, 42),
    .selectionEdge = rgb(0x315e70),
    .focus = rgb(0x00656b),
    .temperature = rgb(0x7f3042),
    .contributorFill = rgb(0x425978, 51),
    .graphs = {{
        {rgb(lightGraphColors.resources[0]), rgb(0x654309)}, // CPU
        {rgb(lightGraphColors.resources[1]), rgb(0x173d77)}, // RAM
        {rgb(lightGraphColors.resources[2]), rgb(0x513477)}, // Disk
        {rgb(lightGraphColors.resources[3]), rgb(0x354556)}, // Network
        {rgb(lightGraphColors.resources[4]), rgb(0x1b4e29)}, // GPU
        {rgb(lightGraphColors.resources[5]), rgb(0x00514d)}, // VRAM
    }},
};

struct SurfaceColors {
    ImU32 canvas, panel, control, hover, pressed, border, ink, muted, selected, thumb;
};
constexpr SurfaceColors night{rgb(0x040509), rgb(0x0b0e13), rgb(0x151a21), rgb(0x222c36), rgb(0x303c49),
                              rgb(0x35414e), rgb(0xe9edf3), rgb(0xaebac7), rgb(0x223039), rgb(0x74879a)};
constexpr SurfaceColors day{rgb(0xf7f9fc), rgb(0xffffff), rgb(0xe8edf4), rgb(0xdce5ee), rgb(0xd1dde9),
                            rgb(0xa6b4c4), rgb(0x172333), rgb(0x424f60), rgb(0xdceaef), rgb(0x637c93)};

auto styleColors(const SurfaceColors& surface, const PlotPalette& plot) {
    std::array<ImVec4, ImGuiCol_COUNT> colors{};
    auto set = [&](ImU32 value, std::initializer_list<ImGuiCol> roles) {
        for (auto role : roles)
            colors[role] = ImGui::ColorConvertU32ToFloat4(value);
    };
    set(surface.ink, {ImGuiCol_Text, ImGuiCol_InputTextCursor, ImGuiCol_NavWindowingHighlight});
    set(surface.muted, {ImGuiCol_TextDisabled});
    set(surface.canvas, {ImGuiCol_WindowBg, ImGuiCol_TitleBg, ImGuiCol_DockingEmptyBg});
    set(surface.panel, {ImGuiCol_PopupBg, ImGuiCol_MenuBarBg, ImGuiCol_TitleBgActive, ImGuiCol_TitleBgCollapsed,
                        ImGuiCol_TableHeaderBg, ImGuiCol_TableRowBgAlt, ImGuiCol_TabDimmed, ImGuiCol_ScrollbarBg});
    set(surface.control, {ImGuiCol_FrameBg, ImGuiCol_Button, ImGuiCol_Tab, ImGuiCol_TabDimmedSelected});
    set(surface.hover, {ImGuiCol_ButtonHovered, ImGuiCol_FrameBgHovered, ImGuiCol_HeaderHovered, ImGuiCol_TabHovered});
    set(surface.pressed, {ImGuiCol_FrameBgActive, ImGuiCol_ButtonActive, ImGuiCol_HeaderActive});
    set(surface.selected, {ImGuiCol_Header, ImGuiCol_TabSelected, ImGuiCol_CheckboxSelectedBg});
    set(surface.border, {ImGuiCol_Border, ImGuiCol_TableBorderStrong, ImGuiCol_ScrollbarGrab, ImGuiCol_ResizeGrip});
    set(plot.divider, {ImGuiCol_Separator, ImGuiCol_TreeLines, ImGuiCol_TableBorderLight});
    set(surface.thumb, {ImGuiCol_ScrollbarGrabHovered, ImGuiCol_SliderGrab, ImGuiCol_TabDimmedSelectedOverline});
    set(plot.accent, {ImGuiCol_PlotLines, ImGuiCol_PlotHistogram, ImGuiCol_SliderGrabActive, ImGuiCol_TextLink,
                      ImGuiCol_CheckMark, ImGuiCol_TabSelectedOverline, ImGuiCol_ScrollbarGrabActive});
    set(plot.pressure, {ImGuiCol_UnsavedMarker, ImGuiCol_PlotHistogramHovered});
    set(plot.focus,
        {ImGuiCol_NavCursor, ImGuiCol_ResizeGripActive, ImGuiCol_ResizeGripHovered, ImGuiCol_SeparatorActive,
         ImGuiCol_SeparatorHovered, ImGuiCol_DragDropTarget, ImGuiCol_PlotLinesHovered});
    set(plot.selectionFill, {ImGuiCol_TextSelectedBg, ImGuiCol_DragDropTargetBg, ImGuiCol_DockingPreview});
    set(rgb(0x030708, 148), {ImGuiCol_ModalWindowDimBg, ImGuiCol_NavWindowingDimBg});
    // Child windows and alternating tables inherit their parent's base surface.
    return colors;
}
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
    style.WindowPadding = {16, 12};
    style.FramePadding = {8, 5};
    style.ItemSpacing = {9, 6};
    style.ItemInnerSpacing = {6, 4};
    style.CellPadding = {8, 5};
    style.FrameRounding = 4;
    style.PopupRounding = 6;
    style.GrabRounding = 3;
    style.ScrollbarRounding = 4;
    style.ScrollbarSize = 12;
    style.GrabMinSize = 11;
    style.WindowBorderSize = 0;
    style.PopupBorderSize = 1;
    style.FrameBorderSize = 1;
    style.ScaleAllSizes(layout);
    style.FontScaleMain = fontScale;
    style.FontScaleDpi = scale_;
    static const std::array themes{styleColors(night, dark), styleColors(day, lightTheme)};
    const auto mix = [theme](ImVec4 a, ImVec4 b) {
        return ImVec4{std::lerp(a.x, b.x, theme), std::lerp(a.y, b.y, theme), std::lerp(a.z, b.z, theme),
                      std::lerp(a.w, b.w, theme)};
    };
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        style.Colors[i] = mix(themes[0][i], themes[1][i]);
    using Channels = std::array<ImU32, sizeof(PlotPalette) / sizeof(ImU32)>;
    constexpr auto darkColors = std::bit_cast<Channels>(dark), lightColors = std::bit_cast<Channels>(lightTheme);
    Channels blended;
    for (size_t i = 0; i < blended.size(); ++i)
        blended[i] = ImGui::ColorConvertFloat4ToU32(
            mix(ImGui::ColorConvertU32ToFloat4(darkColors[i]), ImGui::ColorConvertU32ToFloat4(lightColors[i])));
    colors_ = std::bit_cast<PlotPalette>(blended);
    dirty_ = false;
}
} // namespace procglass
