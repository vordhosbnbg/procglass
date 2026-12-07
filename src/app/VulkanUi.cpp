#include "app/VulkanUi.hpp"
#include "app/FrameWork.hpp"
#include "app/Swapchain.hpp"
#include "app/VulkanCharts.hpp"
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
    : device_(device), before_(ImGui::GetDrawListSharedData()), after_(ImGui::GetDrawListSharedData()),
      plotCommands_(ImGui::GetDrawListSharedData()) {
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

// The stock ImGui backend and the resident-buffer path interpret the same translated commands.
// Swap only the command list during submission. All tooltip vertices and indices stay in place.
void VulkanUi::placeTooltip(ImDrawData& data, const ChartLayer& layers) {
    const auto offset = layers.tooltipOffset;
    if (!layers.tooltip)
        return;
    translated_ = layers.tooltip;
    translation_ = {-1.f + (offset.x - data.DisplayPos.x) * (2.f / data.DisplaySize.x),
                    -1.f + (offset.y - data.DisplayPos.y) * (2.f / data.DisplaySize.y)};
    if (layers.tooltipRevision == preparedTooltip_) {
        tooltipCommands_.swap(translated_->CmdBuffer);
        return;
    }
    preparedTooltip_ = layers.tooltipRevision;
    tooltipCommands_.resize(0);
    ImDrawCmd move;
    move.UserCallback = translateTooltip;
    move.UserCallbackData = &translation_;
    tooltipCommands_.push_back(move);
    // The local mesh fits the complete tooltip. Its only scissor is the viewport.
    for (const auto& cmd : translated_->CmdBuffer)
        tooltipCommands_.push_back(cmd);
    ImDrawCmd reset;
    reset.UserCallback = ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
    tooltipCommands_.push_back(reset);
    tooltipCommands_.swap(translated_->CmdBuffer);
}

void VulkanUi::restoreTooltip() {
    if (translated_) {
        tooltipCommands_.swap(translated_->CmdBuffer);
        translated_ = nullptr;
    }
}

void VulkanUi::translateTooltip(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto& state = *static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    vkCmdPushConstants(state.CommandBuffer, state.PipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, sizeof(float) * 2,
                       sizeof(ImVec2), cmd->UserCallbackData);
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
        if (list != translated_ &&
            std::ranges::any_of(list->CmdBuffer, [](const ImDrawCmd& cmd) { return cmd.UserCallback != nullptr; }))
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
        auto& packet = seenPlots ? after_ : before_;
        commands(packet, batch);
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
    output_.CmdLists.push_back(&plotCommands_);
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
void VulkanUi::upload(VkCommandBuffer command) {
    if (needsUpload()) {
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
}
ImDrawData& VulkanUi::prepare(ImDrawData& data, ChartLayer& layers, FrameResources& target) {
    if (!layers.attached())
        return data;
    if (!storage_.handle && !storage_.create(device_, memory_, windowBytes + numberBytes,
                                             VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
        return data;
    const auto frame = ImGui::GetFrameCount();
    const bool layoutChanged = frame != frame_;
    const bool numbersChanged = layers.numberRevision() != numbersAt_;
    const bool tooltipChanged = layers.tooltipRevision != tooltipAt_;
    if (layoutChanged || numbersChanged || tooltipChanged || bool(translated_) != collectedTooltip_) {
        // A new reading can change the number of glyphs and hence the index-buffer offset.
        if (!collect(data, layers)) {
            frame_ = -1;
            return data;
        }
        for (auto& batch : std::span(batches_).first(count_)) {
            const auto& list = *batch.list;
            const bool number = &list == &layers.numbers;
            if (!(number ? numbersChanged : (layoutChanged || (&list == &layers.inspection && tooltipChanged))))
                continue;
            const auto base = number ? windowBytes : 0;
            auto& dst = number ? numbers_ : window_;
            dst.write(batch.vertices - base, list.VtxBuffer.Data, list.VtxBuffer.size_in_bytes());
            dst.write(batch.indices - base, list.IdxBuffer.Data, list.IdxBuffer.size_in_bytes());
        }
        frame_ = frame;
        numbersAt_ = layers.numberRevision();
        tooltipAt_ = layers.tooltipRevision;
        collectedTooltip_ = translated_ != nullptr;
    }
    if (!stream(target, layers.plots))
        return data;
    return output_;
}

bool VulkanUi::describe(DrawPlan& plan, const ImDrawData& packet) const {
    // The stock backend owns atlas creation, retirement and arbitrary texture updates.
    if (&packet != &output_ || (packet.Textures && std::ranges::any_of(*packet.Textures, [](auto* texture) {
                                    return texture->Status != ImTextureStatus_OK;
                                })))
        return false;
    plan.begin(packet);
    const Batch* bound{};
    auto translation = plan.translation();
    for (const auto* list : packet.CmdLists) {
        const Batch* plot = list == &plotCommands_ ? &moving_ : nullptr;
        if (plot)
            bound = plot;
        for (const auto& entry : (plot ? plot->list : list)->CmdBuffer) {
            const auto* cmd = &entry;
            if (cmd->UserCallback == forward) {
                const auto* batch = static_cast<const Batch*>(cmd->UserCallbackData);
                cmd = &batch->list->CmdBuffer[cmd->IdxOffset];
            }
            if (cmd->UserCallback == bind) {
                bound = static_cast<const Batch*>(cmd->UserCallbackData);
            } else if (cmd->UserCallback == ImGui::GetPlatformIO().DrawCallback_ResetRenderState) {
                bound = plot;
                translation = plan.translation();
            } else if (cmd->UserCallback == translateTooltip) {
                translation = *static_cast<const ImVec2*>(cmd->UserCallbackData);
            } else if (cmd->UserCallback) {
                if (plan.clip(cmd->ClipRect) && !VulkanCharts::describe(plan, *cmd))
                    return false;
            } else if (cmd->ElemCount && plan.clip(cmd->ClipRect, DrawPlan::Clip::imgui)) {
                if (!bound || !bound->buffer)
                    return false;
                plan.mesh(bound->buffer, bound->vertices, bound->buffer, bound->indices,
                          reinterpret_cast<VkDescriptorSet>(cmd->GetTexID()), translation, cmd->ElemCount,
                          cmd->IdxOffset, static_cast<int>(cmd->VtxOffset));
            }
        }
    }
    return plan.valid();
}

bool VulkanUi::stream(FrameResources& frame, ImDrawList& list) {
    const auto vertexBytes = static_cast<std::size_t>(list.VtxBuffer.size_in_bytes());
    const auto indexBytes = static_cast<std::size_t>(list.IdxBuffer.size_in_bytes());
    const auto bytes = vertexBytes + indexBytes;
    if (!bytes) {
        moving_ = {&list};
        return true;
    }
    if (!vertexBytes || !indexBytes || bytes > 512 * 1024)
        return false;
    // The acquired image fence has signalled. No outstanding command can read this mapping,
    // including after a resize which waits for the device before replacing the image slots.
    if (bytes > frame.uiCapacity) {
        DeviceBuffer next;
        const auto capacity = std::bit_ceil(bytes);
        if (!next.create(device_, memory_, capacity,
                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
            return false;
        void* mapped{};
        if (vkMapMemory(device_, next.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            next.destroy(device_);
            return false;
        }
        if (frame.mappedUi)
            vkUnmapMemory(device_, frame.ui.memory);
        frame.ui.destroy(device_);
        frame.ui = next;
        frame.mappedUi = mapped;
        frame.uiCapacity = capacity;
        if (auto* work = FrameWork::current)
            ++work->plotBufferMaps;
    }
    std::memcpy(frame.mappedUi, list.VtxBuffer.Data, vertexBytes);
    std::memcpy(static_cast<std::byte*>(frame.mappedUi) + vertexBytes, list.IdxBuffer.Data, indexBytes);
    if (auto* work = FrameWork::current)
        work->geometryBytes += bytes;
    moving_ = {&list, frame.ui.handle, 0, vertexBytes};
    return true;
}

void VulkanUi::prepareFallback(const ImDrawData& packet) {
    if (&packet == &output_) {
        plotCommands_.CmdBuffer.resize(0);
        commands(plotCommands_, moving_);
    }
}

void VulkanUi::commands(ImDrawList& out, Batch& batch) {
    // All output lists carry commands only. Original list-local indices and vertex offsets
    // are relative to the buffer binding, independent of how many windows precede the plot.
    const auto reset = ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
    bool needBinding = true;
    const auto& source = batch.list->CmdBuffer;
    for (int i = 0; i < source.Size; ++i) {
        auto c = source[i];
        if (c.UserCallback == reset) {
            needBinding = true;
        } else {
            if (needBinding && batch.buffer) {
                ImDrawCmd binding;
                binding.UserCallback = bind;
                binding.UserCallbackData = &batch;
                out.CmdBuffer.push_back(binding);
                needBinding = false;
            }
            if (c.UserCallback) {
                c.UserCallback = forward;
                c.UserCallbackData = &batch;
                c.IdxOffset = static_cast<unsigned>(i);
            }
        }
        out.CmdBuffer.push_back(c);
    }
}
void VulkanUi::bind(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto& batch = *static_cast<const Batch*>(cmd->UserCallbackData);
    const auto& state = *static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    vkCmdBindVertexBuffers(state.CommandBuffer, 0, 1, &batch.buffer, &batch.vertices);
    vkCmdBindIndexBuffer(state.CommandBuffer, batch.buffer, batch.indices,
                         sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}
void VulkanUi::forward(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto* list = static_cast<const Batch*>(cmd->UserCallbackData)->list;
    const auto* original = &list->CmdBuffer[cmd->IdxOffset];
    original->UserCallback(list, original);
}
} // namespace procglass
