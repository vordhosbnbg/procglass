#pragma once
#include "app/ChartGlyphs.hpp"

namespace procglass {
struct OverlayMark {
    enum class Kind { line, box, dot, text };
    Kind kind{};
    ImVec2 origin{}, end{};
    ImU32 color{};
    float radius{};
    ImFont* font{};
    const char* text{};
    void paint(ImDrawList& list) const {
        switch (kind) {
        case Kind::line:
            list.AddLine(origin, end, color);
            break;
        case Kind::box:
            list.AddRectFilled(origin, end, color, radius);
            break;
        case Kind::dot:
            list.AddCircleFilled(origin, radius, color, 8);
            break;
        case Kind::text:
            list.AddText(font, radius, origin, color, text);
            break;
        }
    }
};
class ChartOverlay {
  public:
    virtual ~ChartOverlay() = default;
    virtual bool queue(ImDrawList& list, const OverlayMark& mark) = 0;
};
class OverlayBrush {
  public:
    OverlayBrush(ImDrawList& list, ChartOverlay* cache) : list_(list), cache_(cache) {}
    void line(ImVec2 a, ImVec2 b, ImU32 color) const {
        paint({OverlayMark::Kind::line, a, b, color});
    }
    void box(ImVec2 a, ImVec2 b, ImU32 color, float rounding = 0) const {
        paint({OverlayMark::Kind::box, a, b, color, rounding});
    }
    void dot(ImVec2 center, float radius, ImU32 color) const {
        paint({OverlayMark::Kind::dot, center, {}, color, radius});
    }
    void text(ImFont* font, float size, ImVec2 position, ImU32 color, const char* value,
              ChartGlyphs* glyphs = nullptr) const {
        OverlayMark mark{OverlayMark::Kind::text, position, {}, color, size, font, value};
        if (cache_ && cache_->queue(list_, mark))
            return;
        if (glyphs)
            glyphs->draw(list_, *font, size, position, color, value);
        else
            mark.paint(list_);
    }

  private:
    void paint(const OverlayMark& mark) const {
        if (!cache_ || !cache_->queue(list_, mark))
            mark.paint(list_);
    }
    ImDrawList& list_;
    ChartOverlay* cache_;
};
} // namespace procglass
