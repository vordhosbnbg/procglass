#include "app/VulkanStack.hpp"
#include "app/ChartPipeline.hpp"
#include "app/FrameWork.hpp"
#include <bit>
#include <cmath>
#include <imgui_internal.h>

namespace procglass {
namespace {
constexpr std::uint32_t vertexShader[]{
#include "stack.vert.inc"
};
constexpr std::uint32_t fragmentShader[]{
#include "stack.frag.inc"
};
struct View {
    ImVec2 scale, translate, origin, size;
    std::uint32_t start;
    std::int32_t duration;
    float density, fringe;
    std::array<ImU32, 4> palette;
    std::uint32_t first, count, stride, patches;
    std::array<std::uint32_t, 4> left, right;
    float bottomPixel;
};
static_assert(offsetof(View, palette) == 48 && offsetof(View, left) == 80 && sizeof(View) == 116);
constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

void packColumn(std::span<std::uint32_t> words, const CpuStackFrame& frame, std::span<const std::uint8_t> values,
                float height, float density) {
    // Match the immediate painter's cumulative rounding. Each visible physical row
    // uses two bits for its core color, independent of the current theme and opacity.
    std::ranges::fill(words, 0u);
    const float unit = (height - 1) / (frame.online * CpuStackHistory::full);
    unsigned total{}, previous{};
    for (unsigned id = 0; id < values.size(); ++id) {
        const auto value = values[id];
        if (!value || value == CpuStackHistory::offline)
            continue;
        total += value;
        const auto pixels = static_cast<unsigned>(std::round((total * unit) * density));
        const auto pattern = (id % 4) * 0x55555555u;
        while (previous < pixels) {
            const auto offset = previous % 16;
            const auto n = std::min(pixels - previous, 16 - offset);
            const auto mask = UINT32_MAX >> (32 - 2 * n);
            words[2 + previous / 16] |= (pattern & mask) << (2 * offset);
            previous += n;
        }
    }
    words[0] = std::bit_cast<std::uint32_t>(total * unit);
    words[1] = previous;
}
} // namespace

VulkanStack::Group VulkanStack::group(const StackSpan& span) {
    return {static_cast<std::uint32_t>(span.begin.count()), static_cast<std::uint32_t>(span.end.count()),
            static_cast<std::uint32_t>(span.peak.serial) & (capacity - 1)};
}

bool VulkanStack::initialize(VkDevice device, VkRenderPass pass) {
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout_) != VK_SUCCESS)
        return false;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    if (vkCreateDescriptorPool(device, &pool, nullptr, &pool_) != VK_SUCCESS)
        return false;
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool = pool_;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &setLayout_;
    if (vkAllocateDescriptorSets(device, &alloc, &set_) != VK_SUCCESS)
        return false;
    VkPushConstantRange push{stages, 0, sizeof(View)};
    VkPipelineLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout.setLayoutCount = layout.pushConstantRangeCount = 1;
    layout.pSetLayouts = &setLayout_;
    layout.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layout, nullptr, &layout_) != VK_SUCCESS)
        return false;
    VkPipelineVertexInputStateCreateInfo inputs{};
    inputs.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    pipeline_ = createChartPipeline(device, pass, layout_, inputs, vertexShader, fragmentShader);
    return pipeline_ != VK_NULL_HANDLE;
}

void VulkanStack::destroy(VkDevice device) {
    storage_.destroy(device);
    vkDestroyPipeline(device, pipeline_, nullptr);
    vkDestroyPipelineLayout(device, layout_, nullptr);
    vkDestroyDescriptorPool(device, pool_, nullptr);
    vkDestroyDescriptorSetLayout(device, setLayout_, nullptr);
    *this = {};
}

bool VulkanStack::reserve(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, unsigned words) {
    if (words <= reserved_)
        return true;
    const auto next = std::bit_ceil(words);
    const auto bytes = (groupWords + next * capacity) * sizeof(std::uint32_t);
    DeviceBuffer replacement;
    if (!replacement.create(device, memory, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
        return false;
    if (storage_.handle) {
        // A taller plot can outgrow its palette columns. The descriptor and old buffer may
        // still be in submitted frames. Only a capacity increase needs to drain the queue.
        if (vkDeviceWaitIdle(device) != VK_SUCCESS) {
            replacement.destroy(device);
            return false;
        }
        storage_.destroy(device);
    }
    storage_ = replacement;
    VkDescriptorBufferInfo buffer{storage_.handle, 0, bytes};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set_;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    reserved_ = next;
    epoch_ = source_ = 0;
    return true;
}

bool VulkanStack::queue(VkDevice device, const VkPhysicalDeviceMemoryProperties& memory, VkRenderPass pass,
                        const CpuStackPlot& plot, const CpuStackHistory& history, TimeRange range, StackStyle style,
                        ImDrawList& list) {
    const auto groups = plot.groups();
    if (groups.captured.empty())
        return true;
    const auto pixels = std::ceil((style.size.y - 1) * style.density);
    if (plot_ || !(pixels > 0 && pixels <= maxPixels) || range.begin >= range.end ||
        !(list.Flags & ImDrawListFlags_AntiAliasedLines) || list._FringeScale != 1)
        return false;
    if (!pipeline_ && !initialize(device, pass)) {
        destroy(device);
        return false;
    }
    const auto stride = 2 + (static_cast<unsigned>(pixels) + 15) / 16;
    if (!reserve(device, memory, stride))
        return false;
    plot_ = &plot;
    history_ = &history;
    range_ = range;
    style_ = style;
    stride_ = stride;
    fringe_ = (list.Flags & ImDrawListFlags_AntiAliasedLinesUseTex) ? 1.5f : 1.f;
    if (groups.visibleCount) {
        list.AddCallback(draw, this);
        list.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    }
    return true;
}

void VulkanStack::upload(VkCommandBuffer command) {
    if (!plot_)
        return;
    bool writing = false;
    const auto barrier = [&](bool before) {
        const auto shader = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        VkBufferMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        b.srcAccessMask =
            before ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = before ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.buffer = storage_.handle;
        b.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(command, before ? shader | VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                             before ? VK_PIPELINE_STAGE_TRANSFER_BIT : shader, 0, 0, nullptr, 1, &b, 0, nullptr);
    };
    const auto write = [&](unsigned word, std::size_t bytes, const void* values) {
        if (!writing)
            barrier(true);
        writing = true;
        vkCmdUpdateBuffer(command, storage_.handle, word * sizeof(std::uint32_t), bytes, values);
        if (auto* work = FrameWork::current)
            work->historyBytes += bytes;
    };
    const auto groups = plot_->groups();
    const auto& all = groups.captured;
    const auto begin = groups.first, end = begin + all.size();
    const auto first = group(all[0]), last = group(all[all.size() - 1]);
    // Within one epoch, eviction can clip the first group and append can extend
    // the previous tail. All overlapping interior descriptors keep their logical slots.
    const bool full = epoch_ != groups.epoch || begin >= past_;
    auto suffix = full ? begin : past_;
    if (!full) {
        const auto previousTail = end == past_ ? last : group(all[past_ - 1 - begin]);
        if (previousTail != back_)
            --suffix;
    }
    if (!full && suffix > begin && (first_ != begin || front_ != first))
        write(3 * (begin & (capacity - 1)), sizeof(Group), &first);
    std::array<Group, 256> batch;
    while (suffix < end) {
        const unsigned slot = suffix & (capacity - 1);
        const auto n = std::min<std::size_t>({end - suffix, batch.size(), capacity - slot});
        for (std::size_t i = 0; i < n; ++i)
            batch[i] = group(all[suffix - begin + i]);
        write(3 * slot, n * sizeof(Group), batch.data());
        suffix += n;
    }
    epoch_ = groups.epoch;
    first_ = begin;
    past_ = end;
    front_ = first;
    back_ = last;

    const bool reset = source_ != history_->identity() || height_ != style_.size.y || density_ != style_.density;
    const PlotParts frames{history_->intervals()};
    const auto firstSerial = frames[0].serial, lastSerial = frames[frames.size() - 1].serial;
    auto serial = reset ? firstSerial : std::max(firstSerial, uploaded_ + 1);
    if (serial <= lastSerial)
        staging_.resize(65536 / sizeof(std::uint32_t));
    while (serial <= lastSerial) {
        const unsigned slot = serial & (capacity - 1);
        const auto n = std::min<std::size_t>({lastSerial - serial + 1, capacity - slot, staging_.size() / stride_});
        for (std::size_t i = 0; i < n; ++i) {
            const auto& frame = frames[serial - firstSerial + i];
            packColumn(std::span(staging_).subspan(i * stride_, stride_), frame, history_->values(frame), style_.size.y,
                       style_.density);
        }
        write(groupWords + slot * stride_, n * stride_ * sizeof(std::uint32_t), staging_.data());
        serial += n;
    }
    source_ = history_->identity();
    uploaded_ = lastSerial;
    height_ = style_.size.y;
    density_ = style_.density;
    if (writing)
        barrier(false);
}

void VulkanStack::draw(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto& self = *static_cast<const VulkanStack*>(cmd->UserCallbackData);
    const auto command = chartCommand(*cmd);
    if (!command)
        return;
    const auto& data = *ImGui::GetDrawData();
    const auto groups = self.plot_->groups();
    const auto& s = self.style_;
    const ImVec2 scale{2 / data.DisplaySize.x, 2 / data.DisplaySize.y};
    const auto edge = [](const StackSpan* span) {
        const auto g = span ? group(*span) : Group{};
        return std::array<std::uint32_t, 4>{g.begin, g.end, g.row, 0};
    };
    const float bottom = (s.origin.y + s.size.y - data.DisplayPos.y) * s.density;
    const View view{scale,
                    {-1 - data.DisplayPos.x * scale.x, -1 - data.DisplayPos.y * scale.y},
                    s.origin,
                    s.size,
                    static_cast<std::uint32_t>(self.range_.begin.count()),
                    static_cast<std::int32_t>((self.range_.end - self.range_.begin).count()),
                    s.density,
                    self.fringe_,
                    s.palette,
                    static_cast<std::uint32_t>(groups.first + groups.visibleFrom),
                    static_cast<std::uint32_t>(groups.visibleCount),
                    self.stride_,
                    (groups.left ? 1u : 0u) | (groups.right ? 2u : 0u),
                    edge(groups.left),
                    edge(groups.right),
                    std::ceil(bottom - .5f) - 1};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, self.pipeline_);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, self.layout_, 0, 1, &self.set_, 0, nullptr);
    vkCmdPushConstants(command, self.layout_, stages, 0, sizeof(view), &view);
    vkCmdDraw(command, 12, view.count, 0, 0);
}
} // namespace procglass
