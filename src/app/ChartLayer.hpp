#pragma once
#include <algorithm>
#include <cstdint>
#include <imgui.h>

namespace procglass {
// The hardware window owns controls and labels. Both paint layers share its clip and stacking
// order. Numeric fields can survive several plot positions between changes of reading.
class ChartLayer {
  public:
    ChartLayer() : plots(ImGui::GetDrawListSharedData()), numbers(ImGui::GetDrawListSharedData()) {}
    [[nodiscard]] bool attached() const {
        return owner_ != nullptr;
    }
    void clear() {
        owner_ = nullptr;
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
            return;
        }
    }
    void detachFrom(ImDrawData& data) {
        for (int i = data.CmdListsCount - 1; i >= 0; --i) {
            const auto* list = data.CmdLists[i];
            if (list != &plots && list != &numbers)
                continue;
            data.CmdLists.erase(data.CmdLists.begin() + i);
            --data.CmdListsCount;
            data.TotalVtxCount -= list->VtxBuffer.Size;
            data.TotalIdxCount -= list->IdxBuffer.Size;
        }
    }
    // Window geometry stays at its last layout position. The renderer translates a settled tooltip at draw time.
    ImDrawList* tooltip{};
    ImVec2 tooltipOffset{};
    ImDrawList plots, numbers;

  private:
    std::uint64_t numberRevision_{};
    ImDrawList* owner_{};
    ImVec2 min_{}, max_{};
};
} // namespace procglass
