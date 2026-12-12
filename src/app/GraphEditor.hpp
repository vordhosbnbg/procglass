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
        // The changing plot keeps its natural height and is clipped to the opening between rows.
        int changing{-1}, gap{-1};
        float full{}, opening{};
        [[nodiscard]] float height(int row) const {
            return row == changing ? full : rowHeight;
        }
        [[nodiscard]] float bottom(int count) const {
            return origin.y + (count - int(changing >= 0)) * rowHeight + opening;
        }
    };
    void advance(bool editing, double now, bool animate);
    [[nodiscard]] float controls() const {
        return static_cast<float>(controls_.value());
    }
    [[nodiscard]] bool transitioning() const {
        return controls_.moving() || change_.progress.moving();
    }
    [[nodiscard]] bool removing() const {
        return change_.removed.has_value();
    }
    [[nodiscard]] const GraphSpec& outgoing() const {
        return *change_.removed;
    }
    int displayRows(ResolvedGraphs& graphs);
    [[nodiscard]] Area arrange(Area area) const;
    [[nodiscard]] float top(const Area& area, int row) const;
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
        return moving_ || transitioning();
    }
    void cancelDrag() {
        raised_ = target_ = -1;
        moving_ = false;
    }
    void returnToOrigin() {
        target_ = -1;
    }
    bool draw(DesktopPreferences& preferences, const DeviceNames& devices, const ResolvedGraphs& resolved, int& focus,
              Area area, bool add, double now, bool animate);

  private:
    [[nodiscard]] int destination(int row) const;
    void followPointer(Area area, int count);
    void startChange(int index, int count, float height, double now, bool animate);
    struct Change {
        EasedValue progress{1};
        int index{}, count{};
        float previousHeight{};
        std::optional<GraphSpec> removed;
        GraphRow row{};
    } change_;
    EasedValue controls_;
    std::array<EasedValue, GraphLayout::limit> positions_;
    int raised_{-1}, target_{-1}, rowCount_{};
    float grip_{};
    bool moving_{};
};
} // namespace procglass
