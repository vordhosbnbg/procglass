#include "app/VulkanUi.hpp"
#include "app/FrameWork.hpp"
#include <bit>
#include <cstring>
#include <imgui_impl_vulkan.h>

namespace procglass {
namespace {
constexpr std::size_t aligned(std::size_t bytes) {
    return (bytes + 3) & ~std::size_t{3};
}
} // namespace
VulkanUi::VulkanUi(VkPhysicalDevice physical, VkDevice device)
    : device_(device), before_(ImGui::GetDrawListSharedData()), after_(ImGui::GetDrawListSharedData()) {
    vkGetPhysicalDeviceMemoryProperties(physical, &memory_);
}
VulkanUi::~VulkanUi() {
    storage_.destroy(device_);
}

void VulkanUi::Mirror::write(std::size_t offset, const void* src, std::size_t bytes) {
    if (!bytes)
        return;
    const auto end = offset + aligned(bytes);
    if (end > words.size() * sizeof(words[0])) {
        words.reserve(std::bit_ceil(end / sizeof(words[0])));
        words.resize(end / sizeof(words[0]));
    } else if (!std::memcmp(words.data() + offset / 4, src, bytes))
        return;
    std::memcpy(words.data() + offset / 4, src, bytes);
    dirtyBegin = dirtyEnd ? std::min(dirtyBegin, offset) : offset;
    dirtyEnd = std::max(dirtyEnd, end);
}
std::size_t VulkanUi::Mirror::upload(VkCommandBuffer command, VkBuffer buffer, std::size_t base) {
    const auto bytes = dirtyEnd - dirtyBegin;
    for (auto pos = dirtyBegin; pos < dirtyEnd;) {
        const auto count = std::min<std::size_t>(65536, dirtyEnd - pos);
        vkCmdUpdateBuffer(command, buffer, base + pos, count, words.data() + pos / 4);
        pos += count;
    }
    dirtyBegin = dirtyEnd = 0;
    return bytes;
}

bool VulkanUi::collect(ImDrawData& data, ChartLayer& layers) {
    if (data.CmdListsCount > static_cast<int>(batches_.size()))
        return false;
    std::size_t windowUsed{}, numberUsed{};
    bool seenPlots = false;
    count_ = 0;
    before_.CmdBuffer.resize(0);
    after_.CmdBuffer.resize(0);
    for (const auto* list : data.CmdLists) {
        if (list == &layers.plots) {
            seenPlots = true;
            continue;
        }
        if (std::ranges::any_of(list->CmdBuffer, [](const ImDrawCmd& cmd) { return cmd.UserCallback != nullptr; }))
            return false;
        if (list->IdxBuffer.empty() || list->VtxBuffer.empty())
            continue;
        const bool numbers = list == &layers.numbers;
        auto& used = numbers ? numberUsed : windowUsed;
        const auto base = numbers ? windowBytes : 0;
        const auto vertices = static_cast<std::size_t>(list->VtxBuffer.size_in_bytes());
        const auto indices = static_cast<std::size_t>(list->IdxBuffer.size_in_bytes());
        auto& batch = batches_[count_++];
        batch = {list, storage_.handle, base + used, base + used + vertices};
        used += vertices + aligned(indices);
        if (used > (numbers ? numberBytes : windowBytes))
            return false;
        ImDrawCmd cmd;
        cmd.UserCallback = draw;
        cmd.UserCallbackData = &batch;
        (seenPlots ? after_ : before_).CmdBuffer.push_back(cmd);
    }
    if (!seenPlots || !count_)
        return false;
    output_.CmdLists.resize(0);
    const auto add = [&](ImDrawList& list) {
        if (list.CmdBuffer.empty())
            return;
        ImDrawCmd reset;
        reset.UserCallback = ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
        list.CmdBuffer.push_back(reset);
        output_.CmdLists.push_back(&list);
    };
    add(before_);
    output_.CmdLists.push_back(&layers.plots);
    add(after_);
    output_.CmdListsCount = output_.CmdLists.Size;
    output_.DisplayPos = data.DisplayPos;
    output_.DisplaySize = data.DisplaySize;
    output_.FramebufferScale = data.FramebufferScale;
    output_.OwnerViewport = data.OwnerViewport;
    output_.Textures = data.Textures;
    output_.Valid = true;
    return true;
}

void VulkanUi::barrier(VkCommandBuffer command, bool before) const {
    constexpr auto reads = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
    VkBufferMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    b.buffer = storage_.handle;
    b.size = VK_WHOLE_SIZE;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.srcAccessMask = before ? reads | VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = before ? VK_ACCESS_TRANSFER_WRITE_BIT : reads;
    vkCmdPipelineBarrier(
        command,
        before ? VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        before ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1, &b, 0, nullptr);
}
ImDrawData& VulkanUi::prepare(VkCommandBuffer command, ImDrawData& data, ChartLayer& layers) {
    if (!layers.attached())
        return data;
    if (!storage_.handle && !storage_.create(device_, memory_, windowBytes + numberBytes,
                                             VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
        return data;
    const auto frame = ImGui::GetFrameCount();
    const bool layoutChanged = frame != frame_;
    const bool numbersChanged = layers.numberRevision() != numbersAt_;
    if (layoutChanged || numbersChanged) {
        // A new reading can change the number of glyphs and hence the index-buffer offset.
        if (!collect(data, layers)) {
            frame_ = -1;
            return data;
        }
        for (auto& batch : std::span(batches_).first(count_)) {
            const auto& list = *batch.list;
            const bool number = &list == &layers.numbers;
            if (!(number ? numbersChanged : layoutChanged))
                continue;
            const auto base = number ? windowBytes : 0;
            auto& dst = number ? numbers_ : window_;
            dst.write(batch.vertices - base, list.VtxBuffer.Data, list.VtxBuffer.size_in_bytes());
            dst.write(batch.indices - base, list.IdxBuffer.Data, list.IdxBuffer.size_in_bytes());
        }
        if (window_.dirtyEnd || numbers_.dirtyEnd) {
            barrier(command, true);
            const auto w = window_.upload(command, storage_.handle, 0);
            const auto n = numbers_.upload(command, storage_.handle, windowBytes);
            barrier(command, false);
            if (auto* work = FrameWork::current) {
                work->windowBytes += w;
                work->numberBytes += n;
                work->geometryBytes += w + n;
            }
        }
        frame_ = frame;
        numbersAt_ = layers.numberRevision();
    }
    output_.TotalVtxCount = layers.plots.VtxBuffer.Size;
    output_.TotalIdxCount = layers.plots.IdxBuffer.Size;
    return output_;
}

void VulkanUi::draw(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto& batch = *static_cast<const Batch*>(cmd->UserCallbackData);
    const auto& state = *static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    const auto command = state.CommandBuffer;
    vkCmdBindVertexBuffers(command, 0, 1, &batch.buffer, &batch.vertices);
    vkCmdBindIndexBuffer(command, batch.buffer, batch.indices,
                         sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    const auto& data = *ImGui::GetDrawData();
    const auto pos = data.DisplayPos, scale = data.FramebufferScale;
    const auto width = static_cast<int>(data.DisplaySize.x * scale.x);
    const auto height = static_cast<int>(data.DisplaySize.y * scale.y);
    VkDescriptorSet bound{};
    for (const auto& c : batch.list->CmdBuffer) {
        const float x = std::max(0.f, (c.ClipRect.x - pos.x) * scale.x),
                    y = std::max(0.f, (c.ClipRect.y - pos.y) * scale.y);
        const float right = std::min(float(width), (c.ClipRect.z - pos.x) * scale.x),
                    bottom = std::min(float(height), (c.ClipRect.w - pos.y) * scale.y);
        if (x >= right || y >= bottom || !c.ElemCount)
            continue;
        const VkRect2D rect{{static_cast<int>(x), static_cast<int>(y)},
                            {static_cast<unsigned>(right - x), static_cast<unsigned>(bottom - y)}};
        vkCmdSetScissor(command, 0, 1, &rect);
        const auto texture = (VkDescriptorSet)c.GetTexID();
        if (bound != texture)
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, state.PipelineLayout, 0, 1, &texture, 0,
                                    nullptr);
        bound = texture;
        vkCmdDrawIndexed(command, c.ElemCount, 1, c.IdxOffset, c.VtxOffset, 0);
    }
}
} // namespace procglass
