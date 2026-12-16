#include "app/TitleBar.hpp"
#include "app/IconButton.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace procglass {
namespace {
void drawPlus(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const float r = size * .24f, stroke = std::max(1.5f, size * .065f);
    draw->AddLine({center.x - r, center.y}, {center.x + r, center.y}, color, stroke);
    draw->AddLine({center.x, center.y - r}, {center.x, center.y + r}, color, stroke);
}

void drawLive(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const float stroke = std::max(1.25f, size * .055f);
    draw->AddCircleFilled(center, size * .085f, color, 12);
    for (float angle : {0.f, std::numbers::pi_v<float>}) {
        for (float radius : {.18f, .31f}) {
            draw->PathArcTo(center, radius * size, angle - .85f, angle + .85f, 10);
            draw->PathStroke(color, stroke);
        }
    }
}

void drawPencil(ImVec2 center, float size, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const auto point = [=](float x, float y) { return ImVec2{center.x + x * size, center.y + y * size}; };
    const float stroke = std::max(1.25f, size * .055f);
    const ImVec2 outline[]{point(-.26f, .26f), point(-.22f, .10f), point(.14f, -.26f), point(.26f, -.14f),
                           point(-.10f, .22f)};
    draw->AddPolyline(outline, 5, color, stroke, ImDrawFlags_Closed);
    draw->AddLine(point(.05f, -.17f), point(.17f, -.05f), color, stroke);
}
} // namespace

SDL_HitTestResult TitleBar::hit(int x, int y, int width, int height, bool maximized) const {
    // At the screen edges a maximized control remains clickable up to the last pixel.
    if (!maximized) {
        const bool left = x < edge_, right = x >= width - edge_;
        if (y < edge_)
            return left ? SDL_HITTEST_RESIZE_TOPLEFT : right ? SDL_HITTEST_RESIZE_TOPRIGHT : SDL_HITTEST_RESIZE_TOP;
        if (y >= height - edge_)
            return left    ? SDL_HITTEST_RESIZE_BOTTOMLEFT
                   : right ? SDL_HITTEST_RESIZE_BOTTOMRIGHT
                           : SDL_HITTEST_RESIZE_BOTTOM;
        if (left)
            return SDL_HITTEST_RESIZE_LEFT;
        if (right)
            return SDL_HITTEST_RESIZE_RIGHT;
    }
    return y < height_ && x < width - controlsWidth_ ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
}

TitleBarInput TitleBar::draw(WindowState window, Appearance& appearance, double now, bool following, bool editing,
                             float editMix, SettingsDialog& settings, WorkloadCaptureStatus capture) {
    const auto& colors = appearance.palette();
    const auto* vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    const float unit = std::max(1.f, ImGui::GetStyle().FramePadding.y);
    height_ = std::ceil(std::max(em * 2.1f, ImGui::GetFrameHeight() + 2 * unit));
    // Shrink the entire control group together when the title has run out of space.
    const float tools = 3 + editMix;
    const float slot = std::min(height_, vp->Size.x / (tools + (window.customBar ? 4.5f : .5f)));
    const float buttonWidth = window.customBar ? std::round(slot * 1.25f) : 0.f;
    const float gap = std::round(slot * .25f);
    controlsWidth_ = 3 * buttonWidth + gap + tools * slot;
    edge_ = std::clamp(unit + 2.f, 3.f, height_ / 4.f);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize({vp->Size.x, height_});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,
                          ImGui::GetStyleColorVec4(window.focused ? ImGuiCol_TitleBgActive : ImGuiCol_TitleBg));
    ImGui::Begin("ProcGlass title bar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    auto* draw = ImGui::GetWindowDrawList();
    const auto pos = ImGui::GetWindowPos();
    const float mid = pos.y + height_ * .5f;
    const float start = pos.x + vp->Size.x - controlsWidth_;
    const float windowStart = start + tools * slot + gap;
    if (window.customBar) {
        draw->PushClipRect(pos, {start, pos.y + height_}, true);
        const float r = em * .43f;
        const ImVec2 lens{pos.x + em * 1.1f, mid - r * .18f};
        draw->AddLine({lens.x + r * .65f, lens.y + r * .65f}, {lens.x + r * 1.52f, lens.y + r * 1.52f}, colors.accent,
                      std::max(1.5f, r * .36f));
        draw->AddCircle(lens, r, colors.accent, 24, std::max(1.3f, r * .24f));
        const ImVec2 pulse[]{{lens.x - r * .66f, lens.y + r * .12f}, {lens.x - r * .38f, lens.y + r * .12f},
                             {lens.x - r * .18f, lens.y - r * .45f}, {lens.x + r * .1f, lens.y + r * .43f},
                             {lens.x + r * .33f, lens.y - r * .11f}, {lens.x + r * .62f, lens.y - r * .11f}};
        draw->AddPolyline(pulse, 6, colors.accent, 1.f, ImDrawFlags_None);
        const char* title = "ProcGlass";
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (settings.adaReplay)
            title = "Simulated Ada · ProcGlass";
#endif
        draw->AddText({pos.x + 2.15f * em, mid - .5f * em},
                      ImGui::GetColorU32(window.focused ? ImGuiCol_Text : ImGuiCol_TextDisabled), title);
        draw->PopClipRect();
        const float separator = windowStart - gap * .5f;
        draw->AddLine({separator, mid - slot * .24f}, {separator, mid + slot * .24f}, colors.divider);
    }
    TitleBarInput input;
    const float size = std::max(1.f, std::round(slot * .82f));
    float index = editMix;
    const auto position = [&] {
        ImGui::SetCursorScreenPos(
            {std::round(start + index++ * slot + (slot - size) * .5f), std::round(mid - size * .5f)});
    };
    if (editing && editMix == 1) {
        ImGui::SetCursorScreenPos({std::round(start + (slot - size) * .5f), std::round(mid - size * .5f)});
        const auto& rows = settings.preferences.graphs.rows;
        ImGui::BeginDisabled(rows && rows->size() >= GraphLayout::limit);
        input.addGraph = iconButton("Add graph", {size, size}, false, drawPlus);
        ImGui::SetItemTooltip("Add graph");
        ImGui::EndDisabled();
    } else if (editMix > 0) {
        drawPlus({start + slot * editMix * .5f, mid}, size * editMix, ImGui::GetColorU32(ImGuiCol_Text, editMix));
    }
    if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
        ImGui::Shortcut(ImGuiKey_F10, ImGuiInputFlags_RouteGlobal)) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
    }
    position();
    input.toggleFollow =
        iconButton("Follow live", {size, size}, following, drawLive, &hover_[3], now, appearance.animateTransitions);
    ImGui::SetItemTooltip("%s", following ? "Pause live scrolling" : "Follow live");
    position();
    input.toggleEdit =
        iconButton("Edit graphs", {size, size}, editing, drawPencil, &hover_[4], now, appearance.animateTransitions);
    ImGui::SetItemTooltip("%s", editing ? "Done editing" : "Edit graphs");
    position();
    settings.draw(size, appearance, now, capture);
    constexpr const char* labels[]{"Minimize", "Maximize", "Close"};
    constexpr WindowAction actions[]{WindowAction::minimize, WindowAction::toggleMaximize, WindowAction::close};
    for (unsigned i = 0; window.customBar && i < 3; ++i) {
        const ImVec2 corner{windowStart + i * buttonWidth, pos.y};
        ImGui::SetCursorScreenPos(corner);
        if (ImGui::InvisibleButton(labels[i], {buttonWidth, height_}, ImGuiButtonFlags_EnableNav))
            input.window = actions[i];
        const auto highlight = static_cast<float>(
            hover_[i].approach(ImGui::IsItemHovered() || ImGui::IsItemActive(), now, appearance.animateTransitions));
        if (highlight > 0) {
            const auto background = ImGui::IsItemActive() ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered;
            draw->AddRectFilled(corner, {corner.x + buttonWidth, corner.y + height_},
                                ImGui::GetColorU32(background, highlight));
        }
        const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
        const float x = corner.x + .5f * buttonWidth, g = std::min(em * .27f, buttonWidth * .25f);
        const float pen = std::max(1.f, em / 12);
        if (i == 0) {
            draw->AddLine({x - g, mid + g * .45f}, {x + g, mid + g * .45f}, ink, pen);
        } else if (i == 1) {
            if (window.maximized) {
                draw->AddLine({x - g * .45f, mid - g}, {x + g, mid - g}, ink, pen);
                draw->AddLine({x + g, mid - g}, {x + g, mid + g * .45f}, ink, pen);
                draw->AddRect({x - g, mid - g * .45f}, {x + g * .45f, mid + g}, ink, 0.f, pen);
            } else
                draw->AddRect({x - g, mid - g}, {x + g, mid + g}, ink, 0.f, pen);
        } else {
            draw->AddLine({x - g, mid - g}, {x + g, mid + g}, ink, pen);
            draw->AddLine({x + g, mid - g}, {x - g, mid + g}, ink, pen);
        }
        if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
            draw->AddRect({corner.x + 2, corner.y + 2}, {corner.x + buttonWidth - 2, corner.y + height_ - 2},
                          colors.focus, ImGui::GetStyle().FrameRounding, pen);
        ImGui::SetItemTooltip("%s", i == 1 && window.maximized ? "Restore" : labels[i]);
    }
    draw->AddLine({pos.x, pos.y + height_ - 1}, {pos.x + vp->Size.x, pos.y + height_ - 1}, colors.divider);
    ImGui::End();
    return input;
}
} // namespace procglass
