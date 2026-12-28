#include "app/CachedDrawing.hpp"
#include "app/ChartPipeline.hpp"
#include "app/ChartSpans.hpp"
#include "app/FrameWork.hpp"
#include "app/Swapchain.hpp"
#include <bit>
#include <cstring>

namespace procglass {
namespace {
constexpr std::uint32_t meshVertex[]{
#include "resident.vert.inc"
};
constexpr std::uint32_t meshFragment[]{
#include "resident.frag.inc"
};
constexpr std::uint32_t scalarVertex[]{
#include "resident-staircase.vert.inc"
};
constexpr std::uint32_t scalarFragment[]{
#include "staircase.frag.inc"
};
bool makeSet(VkDevice device, VkDescriptorSetLayout layout, VkDescriptorType type, VkDescriptorPool& pool,
             VkDescriptorSet& set) {
    VkDescriptorPoolSize size{type, 1};
    VkDescriptorPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    info.maxSets = info.poolSizeCount = 1;
    info.pPoolSizes = &size;
    if (vkCreateDescriptorPool(device, &info, nullptr, &pool) != VK_SUCCESS)
        return false;
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    return vkAllocateDescriptorSets(device, &alloc, &set) == VK_SUCCESS;
}
} // namespace
VkClearValue canvasClear(ImU32 canvas) {
    // Match the eight-bit color that ImGui packs into the window rectangle during theme transitions.
    const auto c = ImGui::ColorConvertU32ToFloat4(canvas);
    return {.color = {{c.x, c.y, c.z, c.w}}};
}
void ImageDrawing::destroy(VkDevice device) {
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyDescriptorPool(device, descriptors, nullptr);
    if (mapped)
        vkUnmapMemory(device, buffer.memory);
    buffer.destroy(device);
    *this = {};
}

bool CachedDrawing::initialize(VkPhysicalDevice physical, VkDevice device, uint32_t family, VkRenderPass pass) {
    device_ = device;
    family_ = family;
    vkGetPhysicalDeviceMemoryProperties(physical, &memory_);
    constexpr std::array types{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLER,
                               VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    for (std::size_t i = 0; i < types.size(); ++i) {
        VkDescriptorSetLayoutBinding binding{
            0, types[i], 1, i == 2 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = 1;
        info.pBindings = &binding;
        if (vkCreateDescriptorSetLayout(device, &info, nullptr, &sets_[i]) != VK_SUCCESS)
            return false;
    }
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(std::uint32_t)};
    VkPipelineLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout.setLayoutCount = sets_.size();
    layout.pSetLayouts = sets_.data();
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layout, nullptr, &layout_) != VK_SUCCESS)
        return false;
    VkSamplerCreateInfo sampler{};
    sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.minLod = -1000;
    sampler.maxLod = 1000;
    sampler.maxAnisotropy = 1;
    if (vkCreateSampler(device, &sampler, nullptr, &sampler_) != VK_SUCCESS ||
        !makeSet(device, sets_[1], VK_DESCRIPTOR_TYPE_SAMPLER, descriptors_, samplerSet_))
        return false;
    VkDescriptorImageInfo image{sampler_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = samplerSet_;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

    VkVertexInputBindingDescription binding{0, sizeof(ImDrawVert), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[]{{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ImDrawVert, pos)},
                                              {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ImDrawVert, uv)},
                                              {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ImDrawVert, col)}};
    VkPipelineVertexInputStateCreateInfo inputs{};
    inputs.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    inputs.vertexBindingDescriptionCount = 1;
    inputs.pVertexBindingDescriptions = &binding;
    inputs.vertexAttributeDescriptionCount = 3;
    inputs.pVertexAttributeDescriptions = attrs;
    mesh_ = createChartPipeline(device, pass, layout_, inputs, meshVertex, meshFragment);
    binding = {0, sizeof(ChartInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    attrs[0] = {0, 0, VK_FORMAT_R32G32_UINT, 0};
    attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, 8};
    inputs.vertexAttributeDescriptionCount = 2;
    scalar_ = createChartPipeline(device, pass, layout_, inputs, scalarVertex, scalarFragment);
    return mesh_ && scalar_;
}
void CachedDrawing::destroy() {
    if (!device_)
        return;
    vkDestroyPipeline(device_, scalar_, nullptr);
    vkDestroyPipeline(device_, mesh_, nullptr);
    vkDestroyDescriptorPool(device_, descriptors_, nullptr);
    vkDestroySampler(device_, sampler_, nullptr);
    vkDestroyPipelineLayout(device_, layout_, nullptr);
    for (auto set : sets_)
        vkDestroyDescriptorSetLayout(device_, set, nullptr);
    *this = {};
}

bool CachedDrawing::allocate(ImageDrawing& image, std::size_t count, bool canScroll) {
    image.destroy(device_);
    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.queueFamilyIndex = family_;
    if (vkCreateCommandPool(device_, &pool, nullptr, &image.pool) != VK_SUCCESS)
        return false;
    VkCommandBufferAllocateInfo cmd{};
    cmd.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd.commandPool = image.pool;
    cmd.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd.commandBufferCount = canScroll ? 2 : 1;
    if (vkAllocateCommandBuffers(device_, &cmd, image.commands.data()) != VK_SUCCESS ||
        !makeSet(device_, sets_[2], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, image.descriptors, image.parameters))
        return false;
    auto capacity = std::bit_ceil(count);
    auto bytes = capacity * sizeof(DrawPlan::Params);
    if (!image.buffer.create(device_, memory_, bytes,
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
        vkMapMemory(device_, image.buffer.memory, 0, VK_WHOLE_SIZE, 0, &image.mapped) != VK_SUCCESS)
        return false;
    VkDescriptorBufferInfo range{image.buffer.handle, 0, bytes};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = image.parameters;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &range;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    image.capacity = capacity;
    return true;
}
VkCommandBuffer CachedDrawing::prepare(FrameResources& frame, const Swapchain& target, const DrawPlan& plan,
                                       ImU32 canvas, ScrollFrame scroll) {
    const bool split = !plan.grids.empty();
    if (split &&
        (!target.gridPass || plan.viewport[0] > target.extent.width || plan.viewport[1] > target.extent.height))
        return {};
    auto& image = frame.drawing;
    if (plan.params.size() > image.capacity &&
        !allocate(image, plan.params.size(), target.scrollPass != VK_NULL_HANDLE))
        return {};
    std::memcpy(image.mapped, plan.params.data(), plan.params.size() * sizeof(DrawPlan::Params));
    if (auto* work = FrameWork::current)
        work->parameterBytes += plan.params.size() * sizeof(DrawPlan::Params);
    const bool compatible = image.epoch == epoch_ && image.canvas == canvas && image.viewport == plan.viewport &&
                            image.grids == plan.grids && image.bindings == plan.bindings &&
                            scroll.sameArea(image.scroll);
    const bool partial = compatible && scroll.canReuse(image.scroll);
    const auto command = image.commands[partial ? 1 : 0];
    image.scroll = scroll;
    if (compatible && (!partial || image.scrollRecorded)) {
        if (auto* work = FrameWork::current)
            ++work->commandReuses;
        return command;
    }
    // Both variants use the same fenced parameters. A new reading selects the full
    // variant without discarding the recorded scroll commands for the next refresh.
    if (!compatible) {
        image.bindings.clear();
        image.scrollRecorded = false;
        if (vkResetCommandPool(device_, image.pool, 0) != VK_SUCCESS)
            return {};
    }
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    if (vkBeginCommandBuffer(command, &begin) != VK_SUCCESS)
        return {};
    const auto clear = canvasClear(canvas);
    VkRenderPassBeginInfo render{};
    render.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    render.renderPass = partial ? target.scrollPass : split ? target.gridPass : target.pass;
    render.framebuffer = frame.framebuffer;
    render.renderArea = partial ? scroll.area : VkRect2D{{}, target.extent};
    render.clearValueCount = 1;
    render.pClearValues = &clear;
    vkCmdBeginRenderPass(command, &render, VK_SUBPASS_CONTENTS_INLINE);
    const auto fill = [&](VkClearValue color, std::span<VkClearRect> rects) {
        const auto count = partial ? clipClears(rects, render.renderArea) : unsigned(rects.size());
        const VkClearAttachment background{VK_IMAGE_ASPECT_COLOR_BIT, 0, color};
        if (count)
            vkCmdClearAttachments(command, 1, &background, count, rects.data());
    };
    if (split) {
        DrawPlan::CanvasRects rects;
        const auto count = plan.canvasRects(target.extent, rects);
        fill(clear, std::span(rects).first(count));
    }
    const VkViewport viewport{0, 0, static_cast<float>(plan.viewport[0]), static_cast<float>(plan.viewport[1]), 0, 1};
    vkCmdSetViewport(command, 0, 1, &viewport);
    const std::array sets{samplerSet_, image.parameters};
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 1, sets.size(), sets.data(), 0, nullptr);
    const DrawPlan::Bindings* previous = nullptr;
    auto grid = plan.grids.begin();
    for (unsigned i = 0; i < plan.bindings.size(); ++i) {
        if (grid != plan.grids.end() && grid->binding == i) {
            // Preserve draw order, including any earlier UI underneath this plot.
            auto rect = grid->rect();
            fill(canvasClear(grid->color), {&rect, 1});
            ++grid;
        }
        const auto& b = plan.bindings[i];
        if (!previous || previous->pipeline != b.pipeline)
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              b.pipeline == DrawPlan::Pipeline::mesh ? mesh_ : scalar_);
        if (!previous || previous->vertex != b.vertex || previous->vertices != b.vertices)
            vkCmdBindVertexBuffers(command, 0, 1, &b.vertex, &b.vertices);
        if (!previous || previous->index != b.index || previous->indices != b.indices ||
            previous->indexType != b.indexType)
            vkCmdBindIndexBuffer(command, b.index, b.indices, b.indexType);
        if (!previous || previous->clip != b.clip) {
            VkRect2D rect{{b.clip[0], b.clip[1]}, {static_cast<unsigned>(b.clip[2]), static_cast<unsigned>(b.clip[3])}};
            if (partial)
                rect = intersectArea(rect, scroll.area);
            vkCmdSetScissor(command, 0, 1, &rect);
        }
        if (b.texture && (!previous || previous->texture != b.texture))
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &b.texture, 0, nullptr);
        vkCmdPushConstants(command, layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(i), &i);
        const auto offset = i * sizeof(DrawPlan::Params) + offsetof(DrawPlan::Params, draws);
        vkCmdDrawIndexedIndirect(command, image.buffer.handle, offset, 1, sizeof(VkDrawIndexedIndirectCommand));
        if (b.wraps)
            vkCmdDrawIndexedIndirect(command, image.buffer.handle, offset + sizeof(VkDrawIndexedIndirectCommand), 1,
                                     sizeof(VkDrawIndexedIndirectCommand));
        previous = &b;
    }
    vkCmdEndRenderPass(command);
    if (vkEndCommandBuffer(command) != VK_SUCCESS)
        return {};
    image.scrollRecorded = partial;
    image.viewport = plan.viewport;
    image.epoch = epoch_;
    image.canvas = canvas;
    image.grids = plan.grids;
    image.bindings = plan.bindings;
    if (auto* work = FrameWork::current)
        ++work->commandRecords;
    return command;
}
} // namespace procglass
