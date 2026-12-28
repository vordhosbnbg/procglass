#include "app/VulkanGrid.hpp"
#include "app/ChartPipeline.hpp"
#include "app/FrameWork.hpp"
#include <cstring>
#include <imgui_impl_vulkan.h>

namespace procglass {
void VulkanGrid::destroy(VkDevice device) {
    for (auto& slot : slots_) {
        slot.buffer.destroy(device);
        slot = {};
    }
    scratch_.reset();
    queued_.reset();
}
bool VulkanGrid::build(Slot& slot, const Shape& shape, const GridStyle& style, const GridTicks& ticks,
                       Milliseconds begin) {
    if (!scratch_)
        scratch_ = std::make_unique<ImDrawList>(ImGui::GetDrawListSharedData());
    auto& mesh = *scratch_;
    mesh._ResetForNewFrame();
    mesh.Flags = shape.flags;
    mesh._FringeScale = shape.fringe;
    mesh.PushTexture(ImGui::GetIO().Fonts->TexRef);
    mesh.PushClipRectFullScreen();
    // Keep a complete mesh for the ordinary ImGui path. The cached pass can replace
    // just the interior, leaving fractional outer edges to the same rasterizer.
    unsigned interior = 0;
    const auto a = style.min, b = style.max;
    const auto color = style.background;
    if (shape.split && (color & IM_COL32_A_MASK) == IM_COL32_A_MASK && b.x - a.x > 2 && b.y - a.y > 2) {
        mesh.AddRectFilled({a.x + 1, a.y + 1}, {b.x - 1, b.y - 1}, color);
        interior = mesh.IdxBuffer.Size;
        mesh.AddRectFilled(a, {b.x, a.y + 1}, color);
        mesh.AddRectFilled({a.x, b.y - 1}, b, color);
        mesh.AddRectFilled({a.x, a.y + 1}, {a.x + 1, b.y - 1}, color);
        mesh.AddRectFilled({b.x - 1, a.y + 1}, {b.x, b.y - 1}, color);
    } else {
        mesh.AddRectFilled(a, b, color);
    }
    drawHorizontalGrid(mesh, style);
    const auto fixed = mesh.IdxBuffer.Size;
    drawTimeGrid(mesh, style, ticks, begin);
    mesh.PopClipRect();
    mesh.PopTexture();
    const auto vertices = static_cast<std::size_t>(mesh.VtxBuffer.size_in_bytes());
    const auto indices = static_cast<std::size_t>(mesh.IdxBuffer.size_in_bytes());
    if (vertices + indices > slotBytes)
        return false;
    slot.words.resize((vertices + indices + 3) / 4);
    if (vertices)
        std::memcpy(slot.words.data(), mesh.VtxBuffer.Data, vertices);
    if (indices)
        std::memcpy(reinterpret_cast<std::byte*>(slot.words.data()) + vertices, mesh.IdxBuffer.Data, indices);
    slot.interior = interior;
    slot.fixed = static_cast<unsigned>(fixed);
    slot.total = static_cast<unsigned>(mesh.IdxBuffer.Size);
    slot.indices = vertices;
    slot.shape = shape;
    slot.firstX = gridX(style, ticks.first - begin, ticks.duration);
    slot.texture = ImGui::GetIO().Fonts->TexData;
    slot.textureId = slot.texture->UniqueID;
    slot.dirty = true;
    if (auto* work = FrameWork::current)
        ++work->gridMeshes;
    return true;
}
bool VulkanGrid::queue(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, unsigned index,
                       ImDrawList& list, const GridStyle& style, TimeRange range) {
    if (index >= slots_.size() || queued_[index] || range.begin >= range.end)
        return false;
    auto& slot = slots_[index];
    constexpr auto usage =
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!slot.buffer.handle && !slot.buffer.create(device, memory, slotBytes, usage))
        return false;
    const GridTicks ticks(range);
    const Shape shape{style.min.x,       style.min.y,      style.max.x, style.max.y, style.metricBottom,
                      list._FringeScale, style.background, style.lines, list.Flags,  ticks.duration,
                      ticks.step,        ticks.count,      split_};
    const auto* texture = ImGui::GetIO().Fonts->TexData;
    if ((shape != slot.shape || slot.texture != texture || slot.textureId != texture->UniqueID) &&
        !build(slot, shape, style, ticks, range.begin))
        return false;
    slot.begin = range.begin;
    slot.offset = gridX(style, ticks.first - range.begin, ticks.duration) - slot.firstX;
    queued_.set(index);
    if (slot.total) {
        list.AddCallback(draw, &slot);
        list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    }
    return true;
}
bool VulkanGrid::needsUpload() {
    bool dirty = false;
    const auto* texture = ImGui::GetIO().Fonts->TexData;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        auto& slot = slots_[i];
        if (!queued_[i])
            continue;
        if (slot.texture != texture || slot.textureId != texture->UniqueID) {
            // A later label can repack the atlas after this row queued its white pixel and AA line UVs.
            const auto& s = slot.shape;
            const GridStyle style{{s.left, s.top}, {s.right, s.bottom}, s.metricBottom, s.background, s.lines};
            const GridTicks ticks({slot.begin, slot.begin + s.duration});
            const bool rebuilt = build(slot, s, style, ticks, slot.begin);
            IM_ASSERT(rebuilt); // Only UVs changed, so the existing mesh still fits.
            (void)rebuilt;
            slot.offset = 0;
        }
        dirty |= slot.dirty && !slot.words.empty();
    }
    return dirty;
}
void VulkanGrid::upload(VkCommandBuffer command) {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        auto& slot = slots_[i];
        if (!queued_[i] || !slot.dirty || slot.words.empty())
            continue;
        const auto bytes = slot.words.size() * sizeof(slot.words[0]);
        vkCmdUpdateBuffer(command, slot.buffer.handle, 0, bytes, slot.words.data());
        if (auto* work = FrameWork::current)
            work->gridBytes += bytes;
        slot.dirty = false;
    }
}
bool VulkanGrid::describe(DrawPlan& plan, const ImDrawCmd& cmd) {
    if (cmd.UserCallback != draw)
        return false;
    const auto& slot = *static_cast<const Slot*>(cmd.UserCallbackData);
    const auto texture = reinterpret_cast<VkDescriptorSet>(slot.texture->TexID);
    const auto mesh = [&](unsigned count, unsigned first, ImVec2 shift) {
        plan.mesh(slot.buffer.handle, 0, slot.buffer.handle, slot.indices, texture, plan.translation(shift), count,
                  first, 0);
    };
    const auto& s = slot.shape;
    const auto skip =
        slot.interior && plan.clearGrid({s.left, s.top, s.right, s.bottom}, s.background) ? slot.interior : 0;
    mesh(slot.fixed - skip, skip, {});
    mesh(slot.total - slot.fixed, slot.fixed, {slot.offset, 0});
    return true;
}
void VulkanGrid::draw(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto command = chartCommand(*cmd);
    if (!command)
        return;
    const auto& slot = *static_cast<const Slot*>(cmd->UserCallbackData);
    const auto& state = *static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    const auto image = reinterpret_cast<VkDescriptorSet>(slot.texture->TexID);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, state.PipelineLayout, 0, 1, &image, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &slot.buffer.handle, &zero);
    vkCmdBindIndexBuffer(command, slot.buffer.handle, slot.indices,
                         sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    if (slot.fixed)
        vkCmdDrawIndexed(command, slot.fixed, 1, 0, 0, 0);
    if (slot.total > slot.fixed) {
        const auto& data = *ImGui::GetDrawData();
        const ImVec2 shift{-1 + (slot.offset - data.DisplayPos.x) * (2 / data.DisplaySize.x),
                           -1 - data.DisplayPos.y * (2 / data.DisplaySize.y)};
        vkCmdPushConstants(command, state.PipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, sizeof(ImVec2), sizeof(shift),
                           &shift);
        vkCmdDrawIndexed(command, slot.total - slot.fixed, 1, slot.fixed, 0, 0);
    }
}
} // namespace procglass
