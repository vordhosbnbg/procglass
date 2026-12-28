#pragma once
#include <algorithm>
#include <cstdint>
#include <imgui.h>

namespace procglass {
// Plots and numeric labels share the hardware window clip. The inspection popup draws above the window.
class ChartLayer {
  public:
    ChartLayer()
        : plots(ImGui::GetDrawListSharedData()), numbers(ImGui::GetDrawListSharedData()),
          inspection(ImGui::GetDrawListSharedData()) {}
    [[nodiscard]] bool attached() const {
        return owner_ != nullptr;
    }
    void clear() {
        owner_ = nullptr;
        scrollBounds = {};
        tooltip = nullptr;
        tooltipOffset = {};
    }
    void attach(ImDrawList& owner) {
        owner_ = &owner;
        min_ = owner.GetClipRectMin();
        max_ = owner.GetClipRectMax();
    }
    void begin(ImDrawList& list) const {
        list._ResetForNewFrame();
        list.PushTexture(ImGui::GetIO().Fonts->TexRef);
        list.PushClipRect(min_, max_);
    }
    [[nodiscard]] std::uint64_t numberRevision() const {
        return numberRevision_;
    }
    void end(ImDrawList& list) {
        if (&list == &numbers)
            ++numberRevision_;
        list.PopClipRect();
        list.PopTexture();
        list._PopUnusedDrawCmd();
    }
    void appendTo(ImDrawData& data) {
        if (!owner_)
            return;
        for (int i = 0; i < data.CmdListsCount; ++i) {
            if (data.CmdLists[i] != owner_)
                continue;
            const auto before = data.CmdListsCount;
            data.AddDrawList(&numbers);
            data.AddDrawList(&plots);
            std::rotate(data.CmdLists.begin() + i + 1, data.CmdLists.begin() + before, data.CmdLists.end());
            if (tooltip)
                data.AddDrawList(tooltip);
            return;
        }
    }
    void detachFrom(ImDrawData& data) {
        for (int i = data.CmdListsCount - 1; i >= 0; --i) {
            const auto* list = data.CmdLists[i];
            if (list != &plots && list != &numbers && list != &inspection)
                continue;
            data.CmdLists.erase(data.CmdLists.begin() + i);
            --data.CmdListsCount;
            data.TotalVtxCount -= list->VtxBuffer.Size;
            data.TotalIdxCount -= list->IdxBuffer.Size;
        }
    }
    // Bounds of the moving plots and ruler when the rest of the layout can be reused.
    ImVec4 scrollBounds{};
    // Inspection geometry is local to the popup. Pointer motion only changes its translation.
    ImDrawList* tooltip{};
    ImVec2 tooltipOffset{};
    std::uint64_t tooltipRevision{};
    ImDrawList plots, numbers, inspection;

  private:
    std::uint64_t numberRevision_{};
    ImDrawList* owner_{};
    ImVec2 min_{}, max_{};
};
} // namespace procglass
