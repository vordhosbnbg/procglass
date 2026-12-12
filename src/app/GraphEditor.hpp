#pragma once
#include "app/DesktopPreferences.hpp"
#include <imgui.h>

namespace procglass {
class GraphEditor {
  public:
    struct Area {
        ImVec2 origin;
        float width, rowHeight;
    };
    // Preview only the screen positions. Plots and device bindings keep their original indices until drop.
    void updateDrag(Area area, int count);
    [[nodiscard]] int position(int row) const;
    [[nodiscard]] bool dragging() const {
        return source_ >= 0;
    }
    [[nodiscard]] bool scrolling() const {
        return scrolling_;
    }
    void cancelDrag() {
        source_ = target_ = -1;
        scrolling_ = false;
    }
    bool draw(DesktopPreferences& preferences, const DeviceNames& devices, const ResolvedGraphs& resolved, int& focus,
              Area area, bool add);

  private:
    int source_{-1}, target_{-1};
    bool scrolling_{};
};
} // namespace procglass
