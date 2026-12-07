#include "app/TitleBar.hpp"
#include <algorithm>
#include <cmath>

namespace procglass {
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
    return y < height_ && x < width - 3 * buttonWidth_ ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
}

WindowAction TitleBar::draw(bool maximized, bool focused, const Appearance& appearance, double now) {
    const auto& colors = appearance.palette();
    const auto* vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    const float unit = std::max(1.f, ImGui::GetStyle().FramePadding.y);
    height_ = std::ceil(std::max(em * 2.1f, ImGui::GetFrameHeight() + 2 * unit));
    buttonWidth_ = std::min(vp->Size.x / 3.f, std::round(height_ * 1.25f));
    edge_ = std::clamp(unit + 2.f, 3.f, height_ / 4.f);
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize({vp->Size.x, height_});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,
                          ImGui::GetStyleColorVec4(focused ? ImGuiCol_TitleBgActive : ImGuiCol_TitleBg));
    ImGui::Begin("ProcGlass title bar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus);
    auto* draw = ImGui::GetWindowDrawList();
    const auto pos = ImGui::GetWindowPos();
    const float mid = pos.y + height_ * .5f;
    const float start = pos.x + vp->Size.x - 3 * buttonWidth_;
    draw->PushClipRect(pos, {start, pos.y + height_}, true);
    const float r = em * .43f;
    const ImVec2 lens{pos.x + em * 1.1f, mid - r * .18f};
    draw->AddLine({lens.x + r * .65f, lens.y + r * .65f}, {lens.x + r * 1.52f, lens.y + r * 1.52f}, colors.primary,
                  std::max(1.5f, r * .36f));
    draw->AddCircle(lens, r, colors.primary, 24, std::max(1.3f, r * .24f));
    const ImVec2 pulse[]{{lens.x - r * .66f, lens.y + r * .12f}, {lens.x - r * .38f, lens.y + r * .12f},
                         {lens.x - r * .18f, lens.y - r * .45f}, {lens.x + r * .1f, lens.y + r * .43f},
                         {lens.x + r * .33f, lens.y - r * .11f}, {lens.x + r * .62f, lens.y - r * .11f}};
    draw->AddPolyline(pulse, 6, colors.primary, 1.f, ImDrawFlags_None);
    draw->AddText({pos.x + 2.15f * em, mid - .5f * em},
                  ImGui::GetColorU32(focused ? ImGuiCol_Text : ImGuiCol_TextDisabled), "ProcGlass");
    draw->PopClipRect();
    const bool focusControls = !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                               ImGui::Shortcut(ImGuiKey_F10, ImGuiInputFlags_RouteGlobal);
    if (focusControls) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
    }
    WindowAction action = WindowAction::none;
    constexpr const char* labels[]{"Minimize", "Maximize", "Close"};
    constexpr WindowAction actions[]{WindowAction::minimize, WindowAction::toggleMaximize, WindowAction::close};
    for (unsigned i = 0; i < 3; ++i) {
        const ImVec2 corner{start + i * buttonWidth_, pos.y};
        ImGui::SetCursorScreenPos(corner);
        if (ImGui::InvisibleButton(labels[i], {buttonWidth_, height_}, ImGuiButtonFlags_EnableNav))
            action = actions[i];
        const auto highlight = static_cast<float>(
            hover_[i].approach(ImGui::IsItemHovered() || ImGui::IsItemActive(), now, appearance.animateTransitions));
        if (highlight > 0) {
            const auto background = ImGui::IsItemActive() ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered;
            draw->AddRectFilled(corner, {corner.x + buttonWidth_, corner.y + height_},
                                ImGui::GetColorU32(background, highlight));
        }
        const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
        const float x = corner.x + .5f * buttonWidth_, g = em * .27f;
        const float pen = std::max(1.f, em / 12);
        if (i == 0) {
            draw->AddLine({x - g, mid + g * .45f}, {x + g, mid + g * .45f}, ink, pen);
        } else if (i == 1) {
            if (maximized) {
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
            draw->AddRect({corner.x + 2, corner.y + 2}, {corner.x + buttonWidth_ - 2, corner.y + height_ - 2},
                          colors.focus, ImGui::GetStyle().FrameRounding, pen);
        ImGui::SetItemTooltip("%s", i == 1 && maximized ? "Restore" : labels[i]);
    }
    draw->AddLine({pos.x, pos.y + height_ - 1}, {pos.x + vp->Size.x, pos.y + height_ - 1}, colors.divider);
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    return action;
}
} // namespace procglass
