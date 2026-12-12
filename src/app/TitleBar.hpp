#pragma once
#include "app/SettingsDialog.hpp"
#include <SDL3/SDL_video.h>
#include <algorithm>
#include <array>

namespace procglass {
enum class WindowAction { none, minimize, toggleMaximize, close };

struct WindowState {
    bool customBar{true}, maximized{}, focused{true};
};

struct TitleBarInput {
    WindowAction window{};
    bool toggleFollow{}, toggleEdit{}, addGraph{};
};

class TitleBar {
  public:
    TitleBarInput draw(WindowState window, Appearance& appearance, double now, bool following, bool editing,
                       float editMix, SettingsDialog& settings, WorkloadCaptureStatus capture);
    [[nodiscard]] bool moving() const {
        return std::ranges::any_of(hover_, &EasedValue::moving);
    }
    [[nodiscard]] float height() const {
        return height_;
    }
    [[nodiscard]] SDL_HitTestResult hit(int x, int y, int width, int height, bool maximized) const;

  private:
    std::array<EasedValue, 5> hover_;
    float height_{34}, controlsWidth_{240}, edge_{5};
};
} // namespace procglass
