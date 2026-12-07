#include "app/TooltipText.hpp"
#include "app/Typography.hpp"
#include <algorithm>
#include <imgui_internal.h>

namespace procglass {
TooltipText::TooltipText()
    : normal(ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_Text))),
      muted(ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled))) {}

TooltipText::TooltipText(ImDrawList& list, ImFont& body, ImFont& values, float size) : TooltipText() {
    list_ = &list;
    body_ = &body;
    values_ = &values;
    size_ = size;
    cursor_ = ImGui::GetStyle().WindowPadding;
    list._ResetForNewFrame();
    list.PushTexture(ImGui::GetIO().Fonts->TexRef);
    list.PushClipRectFullScreen();
    list.ChannelsSplit(2);
    list.ChannelsSetCurrent(1);
}

void TooltipText::line(ImU32 color, const char* format, ...) {
    va_list args;
    va_start(args, format);
    const char *begin, *end;
    ImFormatStringToTempBufferV(&begin, &end, format, args);
    va_end(args);
    if (!list_) {
        if (technical)
            ImGui::PushFont(&valueTypeface(), 0.f);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(begin, end);
        ImGui::PopStyleColor();
        if (technical)
            ImGui::PopFont();
        return;
    }
    const auto& style = ImGui::GetStyle();
    auto* font = technical ? values_ : body_;
    const auto text = font->CalcTextSizeA(size_, FLT_MAX, 0, begin, end);
    list_->AddText(font, size_, cursor_, ImGui::GetColorU32(color), begin, end);
    end_ = {cursor_.x + ImTrunc(text.x + .99999f), cursor_.y};
    extent_.x = std::max(extent_.x, end_.x);
    extent_.y = std::max(extent_.y, cursor_.y + text.y);
    cursor_ = {style.WindowPadding.x, ImTrunc(extent_.y + style.ItemSpacing.y)};
}

void TooltipText::sameLine() {
    if (list_)
        cursor_ = {end_.x + ImGui::GetStyle().ItemSpacing.x, end_.y};
    else
        ImGui::SameLine();
}

ImVec2 TooltipText::finish() {
    const auto& style = ImGui::GetStyle();
    const auto pad = style.WindowPadding;
    const ImVec2 size{ImTrunc(ImTrunc(extent_.x - pad.x) + 2 * pad.x), ImTrunc(ImTrunc(extent_.y - pad.y) + 2 * pad.y)};
    list_->ChannelsSetCurrent(0);
    list_->AddRectFilled({}, size, ImGui::GetColorU32(ImGuiCol_PopupBg), style.WindowRounding);
    if (style.PopupBorderSize > 0)
        list_->AddRect({}, size, ImGui::GetColorU32(ImGuiCol_Border), style.WindowRounding, style.PopupBorderSize);
    list_->ChannelsMerge();
    list_->PopClipRect();
    list_->PopTexture();
    list_->_PopUnusedDrawCmd();
    return size;
}
} // namespace procglass
