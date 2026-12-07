#pragma once
#include <imgui.h>

namespace procglass {
bool loadDesktopFonts();

// The atlas owns both faces and its application data identifies the technical face for that context.
inline ImFont& valueTypeface() {
    auto* face = static_cast<ImFont*>(ImGui::GetIO().Fonts->UserData);
    return *(face ? face : ImGui::GetFont());
}
class ValueFont {
  public:
    ValueFont() {
        ImGui::PushFont(&valueTypeface(), 0.f);
    }
    ~ValueFont() {
        ImGui::PopFont();
    }
    ValueFont(const ValueFont&) = delete;
    ValueFont& operator=(const ValueFont&) = delete;
};
inline float valueTextWidth(const char* text) {
    ValueFont values;
    return ImGui::CalcTextSize(text).x;
}
inline void drawValue(ImVec2 position, ImU32 color, const char* text) {
    ValueFont values;
    ImGui::GetWindowDrawList()->AddText(position, color, text);
}
} // namespace procglass
