#include "app/VulkanMarks.hpp"
#include "app/ChartPipeline.hpp"
#include "app/DrawPlan.hpp"
#include "app/FrameWork.hpp"
#include <cmath>
#include <cstring>
#include <imgui_impl_vulkan.h>

namespace procglass {
void VulkanMarks::initialize(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory) {
    device_ = device;
    memory_ = memory;
}
void VulkanMarks::destroy() {
    if (device_)
        storage_.destroy(device_);
    scratch_.reset();
    slots_.clear();
    words_.clear();
    batches_.clear();
    device_ = {};
    count_ = reusable_ = 0;
}
void VulkanMarks::beginFrame() {
    reusable_ = count_;
    count_ = used_ = batchCount_ = 0;
    lastList_ = nullptr;
    atlas_ = nullptr;
    dirty_ = false;
}
bool VulkanMarks::atlasCurrent() const {
    const auto* current = ImGui::GetIO().Fonts->TexData;
    return !atlas_ || (atlas_ == current && atlasId_ == current->UniqueID);
}
bool VulkanMarks::build(Slot& slot, const OverlayMark& mark, const Shape& shape, unsigned offset) {
    if (!scratch_)
        scratch_ = std::make_unique<ImDrawList>(ImGui::GetDrawListSharedData());
    auto& mesh = *scratch_;
    mesh._ResetForNewFrame();
    mesh.Flags = shape.flags;
    mesh._FringeScale = shape.fringe;
    mesh.PushTexture(ImGui::GetIO().Fonts->TexRef);
    mesh.PushClipRect({-FLT_MAX, -FLT_MAX}, {FLT_MAX, FLT_MAX});
    mark.paint(mesh);
    mesh.PopClipRect();
    mesh.PopTexture();
    const auto vertices = static_cast<unsigned>(mesh.VtxBuffer.size_in_bytes());
    const auto indices = static_cast<unsigned>(mesh.IdxBuffer.size_in_bytes());
    const unsigned bytes = (vertices + indices + 3u) & ~3u;
    if (bytes > 65536 || offset + bytes > maxBytes)
        return false;
    if (slot.offset != offset || slot.bytes != bytes)
        reusable_ = std::min(reusable_, count_ + 1);
    const auto words = (offset + bytes) / 4;
    if (words > words_.size())
        words_.resize(words);
    if (vertices)
        std::memcpy(words_.data() + offset / 4, mesh.VtxBuffer.Data, vertices);
    if (indices)
        std::memcpy(words_.data() + (offset + vertices) / 4, mesh.IdxBuffer.Data, indices);
    slot.shape = shape;
    if (mark.text)
        std::memcpy(slot.text.data(), mark.text, std::strlen(mark.text) + 1);
    slot.base = mark.origin;
    slot.offset = offset;
    slot.bytes = bytes;
    slot.firstIndex = (offset + vertices) / sizeof(ImDrawIdx);
    slot.count = static_cast<unsigned>(mesh.IdxBuffer.Size);
    slot.dirty = true;
    if (auto* work = FrameWork::current)
        ++work->overlayMeshes;
    return true;
}
bool VulkanMarks::queue(ImDrawList& list, const OverlayMark& source) {
    if (!(source.color & IM_COL32_A_MASK))
        return true;
    if (count_ >= maxMarks || (source.text && std::strlen(source.text) >= maxText))
        return false;
    auto mark = source;
    if (mark.kind == OverlayMark::Kind::text) {
        mark.origin = {std::trunc(mark.origin.x), std::trunc(mark.origin.y)};
        if (mark.origin.y > list.GetClipRectMax().y || mark.origin.y + mark.radius < list.GetClipRectMin().y)
            return true;
    }
    if (!storage_.handle && !storage_.create(device_, memory_, maxBytes,
                                             VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT))
        return false;
    auto* texture = ImGui::GetIO().Fonts->TexData;
    if (!atlas_) {
        atlas_ = texture;
        atlasId_ = texture->UniqueID;
    }
    const bool segment = mark.kind == OverlayMark::Kind::line || mark.kind == OverlayMark::Kind::box;
    Shape shape{mark.kind,
                segment ? mark.end.x - mark.origin.x : 0.f,
                segment ? mark.end.y - mark.origin.y : 0.f,
                mark.radius,
                list._FringeScale,
                mark.font ? mark.font->CurrentRasterizerDensity : 0.f,
                mark.color,
                list.Flags,
                mark.font,
                texture,
                texture->UniqueID};
    if (count_ == slots_.size())
        slots_.emplace_back();
    auto& slot = slots_[count_];
    // Align each vertex range to a whole ImDrawVert so all marks share one pair of buffer bindings.
    const auto offset =
        static_cast<unsigned>((used_ + sizeof(ImDrawVert) - 1) / sizeof(ImDrawVert) * sizeof(ImDrawVert));
    // Subtracting translated float endpoints can change an otherwise identical width by an ULP.
    // Always compare to the built mesh so successive real changes cannot accumulate unnoticed.
    if (segment) {
        const auto stableExtent = [](float measured, float built, float a, float b) {
            const float tolerance = std::min(1.f / 4096, 2 * FLT_EPSILON * std::max(std::abs(a), std::abs(b)));
            return std::abs(measured - built) <= tolerance ? built : measured;
        };
        shape.width = stableExtent(shape.width, slot.shape.width, mark.origin.x, mark.end.x);
        shape.height = stableExtent(shape.height, slot.shape.height, mark.origin.y, mark.end.y);
    }
    slot.line.reset();
    // Keep ImGui's indices, UVs and ink. A clamped peak changes the length
    // and angle of its connector on every tick, but its topology is fixed.
    constexpr auto textured = ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedLinesUseTex;
    if (mark.kind == OverlayMark::Kind::line && (shape.flags & textured) == textured && shape.fringe == 1.f &&
        slot.count == 6 && count_ < reusable_ && offset == slot.offset &&
        (shape.width != slot.shape.width || shape.height != slot.shape.height)) {
        auto resident = shape;
        resident.width = slot.shape.width;
        resident.height = slot.shape.height;
        if (resident == slot.shape) {
            slot.line = DrawPlan::TexturedLine{mark.origin, mark.end};
            shape = resident;
            if (auto* work = FrameWork::current)
                ++work->lineUpdates;
        }
    }
    if (count_ >= reusable_ || offset != slot.offset || shape != slot.shape ||
        (mark.text && std::strcmp(mark.text, slot.text.data()) != 0)) {
        if (!build(slot, mark, shape, offset))
            return false;
    }
    // ImGui builds the mesh at a whole-pixel origin. Keep the fractional part in
    // the draw translation, including on the frame that first builds the label.
    const float x = mark.motion == TextMotion::scrolling ? source.origin.x : mark.origin.x;
    slot.shift = slot.line ? ImVec2{} : ImVec2{x - slot.base.x, mark.origin.y - slot.base.y};
    dirty_ |= slot.dirty && slot.bytes;
    used_ = offset + slot.bytes;
    ++count_;
    append(list);
    return true;
}
bool VulkanMarks::prepareFallback() {
    // A cached draw can fail after layout. The stock ImGui shader only
    // supports translation, so materialize deferred lines in their old slots.
    for (auto& slot : std::span(slots_).first(count_)) {
        if (!slot.line)
            continue;
        const auto [a, b] = *slot.line;
        auto shape = slot.shape;
        shape.width = b.x - a.x;
        shape.height = b.y - a.y;
        if (!build(slot, {OverlayMark::Kind::line, a, b, shape.color}, shape, slot.offset))
            return false;
        slot.line.reset();
        dirty_ = true;
    }
    return true;
}
void VulkanMarks::append(ImDrawList& list) {
    const auto& clip = list._CmdHeader.ClipRect;
    if (lastList_ == &list && lastCommand_ + 3 == list.CmdBuffer.Size && !list.CmdBuffer.back().ElemCount) {
        const auto& previous = list.CmdBuffer[lastCommand_];
        if (previous.UserCallback == draw && previous.UserCallbackData == &batches_[batchCount_ - 1] &&
            !std::memcmp(&clip, &previous.ClipRect, sizeof(clip))) {
            batches_[batchCount_ - 1].end = count_;
            return;
        }
    }
    if (batchCount_ == batches_.size())
        batches_.emplace_back();
    auto& batch = batches_[batchCount_++];
    batch = {this, count_ - 1, count_};
    list.AddCallback(draw, &batch);
    lastCommand_ = list.CmdBuffer.Size - 2;
    list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    lastList_ = &list;
}
void VulkanMarks::upload(VkCommandBuffer command) {
    for (auto& slot : std::span(slots_).first(count_)) {
        if (slot.dirty && slot.bytes) {
            vkCmdUpdateBuffer(command, storage_.handle, slot.offset, slot.bytes, words_.data() + slot.offset / 4);
            if (auto* work = FrameWork::current)
                work->overlayBytes += slot.bytes;
        }
        slot.dirty = false;
    }
    dirty_ = false;
}
bool VulkanMarks::describe(DrawPlan& plan, const ImDrawCmd& cmd) {
    if (cmd.UserCallback != draw)
        return false;
    const auto& batch = *static_cast<const Batch*>(cmd.UserCallbackData);
    const auto& self = *batch.owner;
    const auto texture = reinterpret_cast<VkDescriptorSet>(self.atlas_->TexID);
    for (const auto& slot : std::span(self.slots_).subspan(batch.begin, batch.end - batch.begin))
        plan.mesh(self.storage_.handle, 0, self.storage_.handle, 0, texture, plan.translation(slot.shift), slot.count,
                  slot.firstIndex, static_cast<int>(slot.offset / sizeof(ImDrawVert)),
                  slot.line ? &*slot.line : nullptr);
    return true;
}
void VulkanMarks::draw(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto command = chartCommand(*cmd);
    if (!command)
        return;
    const auto& batch = *static_cast<const Batch*>(cmd->UserCallbackData);
    auto& self = *batch.owner;
    const auto& state = *static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    const auto texture = reinterpret_cast<VkDescriptorSet>(self.atlas_->TexID);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, state.PipelineLayout, 0, 1, &texture, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &self.storage_.handle, &zero);
    vkCmdBindIndexBuffer(command, self.storage_.handle, 0,
                         sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    const auto& data = *ImGui::GetDrawData();
    const ImVec2 scale{2 / data.DisplaySize.x, 2 / data.DisplaySize.y};
    ImVec2 previous{};
    for (const auto& slot : std::span(self.slots_).subspan(batch.begin, batch.end - batch.begin)) {
        if (!slot.count)
            continue;
        if (previous.x != slot.shift.x || previous.y != slot.shift.y) {
            const ImVec2 translation{-1 + (slot.shift.x - data.DisplayPos.x) * scale.x,
                                     -1 + (slot.shift.y - data.DisplayPos.y) * scale.y};
            vkCmdPushConstants(command, state.PipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, sizeof(ImVec2),
                               sizeof(translation), &translation);
            previous = slot.shift;
        }
        vkCmdDrawIndexed(command, slot.count, 1, slot.firstIndex, static_cast<int>(slot.offset / sizeof(ImDrawVert)),
                         0);
    }
}
} // namespace procglass
