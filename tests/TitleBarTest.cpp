#include "app/TitleBar.hpp"
#include <cmath>

using namespace procglass;

bool checkTargets(float scale) {
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800, 500};
    Appearance appearance;
    appearance.animateTransitions = false;
    appearance.setDesktop(false, scale);
    appearance.apply(true);
    TitleBar bar;
    SettingsDialog settings;
    bool editing = false;
    auto frame = [&](bool maximized = false) {
        ImGui::NewFrame();
        const auto action = bar.draw({.maximized = maximized}, appearance, ImGui::GetTime(), true, editing,
                                     float(editing), settings, {});
        ImGui::Render();
        return action;
    };
    frame();
    frame();
    const auto y = int(bar.height() / 2);
    const auto button = int(std::round(bar.height() * 1.25f));
    if (bar.hit(3, 3, 800, 500, false) != SDL_HITTEST_RESIZE_TOPLEFT ||
        bar.hit(799, 499, 800, 500, false) != SDL_HITTEST_RESIZE_BOTTOMRIGHT ||
        bar.hit(100, y, 800, 500, false) != SDL_HITTEST_DRAGGABLE ||
        bar.hit(100, 250, 800, 500, false) != SDL_HITTEST_NORMAL ||
        bar.hit(799, 0, 800, 500, true) != SDL_HITTEST_NORMAL)
        return false;
    constexpr WindowAction expected[]{WindowAction::minimize, WindowAction::toggleMaximize, WindowAction::close};
    for (int i = 0; i < 3; ++i) {
        const auto x = 800 - (2.5f - i) * button;
        if (bar.hit(x, y, 800, 500, false) != SDL_HITTEST_NORMAL)
            return false;
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        if (frame().window != expected[i])
            return false;
    }
    const float right = io.DisplaySize.x - 3 * button - std::round(bar.height() * .25f);
    const float add = right - 3.5f * bar.height();
    if (bar.hit(add, y, 800, 500, false) != SDL_HITTEST_DRAGGABLE)
        return false;
    editing = true;
    frame();
    for (int i = -1; i < 3; ++i) {
        const auto x = right - (2.5f - i) * bar.height();
        if (bar.hit(x, y, 800, 500, false) != SDL_HITTEST_NORMAL)
            return false;
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        const auto input = frame();
        if (input.window != WindowAction::none || input.addGraph != (i == -1) || input.toggleFollow != (i == 0) ||
            input.toggleEdit != (i == 1) || settings.open() != (i == 2))
            return false;
    }
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    frame();
    if (settings.open())
        return false;
    return true;
}
int main() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels{};
    int w{}, h{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    const bool ok = checkTargets(1.f) && checkTargets(1.5f) && checkTargets(2.f);
    ImGui::DestroyContext();
    return !ok;
}
