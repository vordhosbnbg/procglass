#pragma once
#include "app/Easing.hpp"
#include "core/HardwareHistory.hpp"
#include <array>
#include <imgui.h>

namespace procglass {
enum class ThemeChoice { system, light, dark };
struct SeriesColors {
    ImU32 primary, secondary;
};
struct PlotPalette {
    ImU32 background, grid, divider, accent, pressure, selectionFill, selectionEdge, focus, temperature,
        contributorFill;
    std::array<SeriesColors, static_cast<unsigned>(Resource::vram) + 1> graphs;

    [[nodiscard]] const SeriesColors& series(Resource resource) const {
        return graphs[static_cast<unsigned>(resource)];
    }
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
    void apply(bool freshContext = false, double now = 0);
    [[nodiscard]] bool moving() const {
        return themeMix_.moving() || layoutScale_.moving() || textScale_.moving();
    }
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
    bool systemLight_{}, dirty_{true};
    EasedValue themeMix_, layoutScale_{1}, textScale_{1};
    PlotPalette colors_{};
    float scale_{1};
    int uiPercent_{100}, fontPercent_{100};
};
} // namespace procglass
