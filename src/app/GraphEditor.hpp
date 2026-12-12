#pragma once
#include "app/DesktopPreferences.hpp"
#include "app/Easing.hpp"
#include <array>
#include <imgui.h>

namespace procglass {
class GraphEditor {
  public:
    struct Area {
        ImVec2 origin;
        float width, rowHeight;
    };
    // Preview only the screen positions. Plots and device bindings keep their original indices until drop.
    void updateDrag(Area area, int count, double now, bool animate);
    [[nodiscard]] float position(int row) const {
        return raised_ < 0 ? float(row) : static_cast<float>(positions_[row].value());
    }
    [[nodiscard]] int raised() const {
        return raised_;
    }
    [[nodiscard]] bool dragging() const {
        return target_ >= 0;
    }
    [[nodiscard]] bool moving() const {
        return moving_;
    }
    void cancelDrag() {
        raised_ = target_ = -1;
        moving_ = false;
    }
    void returnToOrigin() {
        target_ = -1;
    }
    bool draw(DesktopPreferences& preferences, const DeviceNames& devices, const ResolvedGraphs& resolved, int& focus,
              Area area, bool add);

  private:
    [[nodiscard]] int destination(int row) const;
    void followPointer(Area area, int count);
    std::array<EasedValue, GraphLayout::limit> positions_;
    int raised_{-1}, target_{-1}, rowCount_{};
    float grip_{};
    bool moving_{};
};
} // namespace procglass
