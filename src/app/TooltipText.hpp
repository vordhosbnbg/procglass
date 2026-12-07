#pragma once
#include <imgui.h>

namespace procglass {
// A chart emits the same text and fonts into a regular tooltip or a retained draw list.
class TooltipText {
  public:
    TooltipText();
    TooltipText(ImDrawList& list, ImFont& body, ImFont& values, float size);
    void line(ImU32 color, const char* format, ...) IM_FMTARGS(3);
    void sameLine();
    ImVec2 finish();

    const ImU32 normal, muted;
    bool technical{};

  private:
    ImDrawList* list_{};
    ImFont *body_{}, *values_{};
    float size_{};
    ImVec2 cursor_{}, end_{}, extent_{};
};
} // namespace procglass
