#pragma once
#include <imgui.h>

namespace procglass {
enum class ThemeChoice { system, light, dark };
struct PlotPalette {
    ImU32 background, grid, divider, primary, secondary, pressure, selectionFill, selectionEdge, focus;
};
class Appearance {
  public:
    static constexpr int minimumPercent = 75, maximumPercent = 200;
    bool animateTransitions{true};
    void setScales(int ui, int font);
    [[nodiscard]] int uiPercent() const {
        return uiPercent_;
    }
    [[nodiscard]] int fontPercent() const {
        return fontPercent_;
    }
    void setDesktop(bool light, float logicalScale);
    void choose(ThemeChoice value);
    void apply(bool freshContext = false);
    [[nodiscard]] ThemeChoice choice() const {
        return choice_;
    }
    [[nodiscard]] bool light() const {
        return choice_ == ThemeChoice::system ? systemLight_ : choice_ == ThemeChoice::light;
    }
    [[nodiscard]] bool pending() const {
        return dirty_;
    }
    [[nodiscard]] float scale() const {
        return scale_;
    }
    [[nodiscard]] const PlotPalette& palette() const;

  private:
    ThemeChoice choice_{};
    bool systemLight_{}, dirty_{true}, appliedLight_{};
    float scale_{1};
    int uiPercent_{100}, fontPercent_{100};
};
} // namespace procglass
