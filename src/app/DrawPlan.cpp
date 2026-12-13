#include "app/DrawPlan.hpp"
#include <algorithm>
#include <cstring>

namespace procglass {
void DrawPlan::begin(const ImDrawData& data) {
    pos_ = data.DisplayPos;
    size_ = data.DisplaySize;
    framebufferScale_ = data.FramebufferScale;
    viewport = {static_cast<unsigned>(size_.x * framebufferScale_.x),
                static_cast<unsigned>(size_.y * framebufferScale_.y)};
    scale_ = {2 / size_.x, 2 / size_.y};
    bindings.clear();
    params.clear();
    valid_ = viewport[0] && viewport[1];
}
bool DrawPlan::clip(const ImVec4& r, Clip source) {
    const auto left = std::max(0.f, (r.x - pos_.x) * framebufferScale_.x);
    const auto top = std::max(0.f, (r.y - pos_.y) * framebufferScale_.y);
    const float width = source == Clip::imgui ? viewport[0] : size_.x * framebufferScale_.x;
    const float height = source == Clip::imgui ? viewport[1] : size_.y * framebufferScale_.y;
    const auto right = std::min(width, (r.z - pos_.x) * framebufferScale_.x);
    const auto bottom = std::min(height, (r.w - pos_.y) * framebufferScale_.y);
    if (right <= left || bottom <= top)
        return false;
    clip_ = {static_cast<int>(left), static_cast<int>(top), static_cast<int>(right - left),
             static_cast<int>(bottom - top)};
    return true;
}
DrawPlan::Params* DrawPlan::add(Bindings value) {
    if (bindings.size() >= 1024) {
        valid_ = false;
        return nullptr;
    }
    bindings.push_back(value);
    return &params.emplace_back();
}
void DrawPlan::mesh(VkBuffer vertex, VkDeviceSize vertices, VkBuffer index, VkDeviceSize indices,
                    VkDescriptorSet texture, ImVec2 translation, unsigned count, unsigned first, int base) {
    if (!count)
        return;
    if (!vertex || !index || !texture) {
        valid_ = false;
        return;
    }
    const auto indexType = sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    // Keep changing subranges in the indirect draw. A shorter numerical readout can move
    // its indices within the same buffer without changing a single recorded binding.
    first += static_cast<unsigned>(indices / sizeof(ImDrawIdx));
    base += static_cast<int>(vertices / sizeof(ImDrawVert));
    vertices %= sizeof(ImDrawVert);
    if (auto* p = add({Pipeline::mesh, vertex, index, vertices, 0, indexType, clip_, texture})) {
        const std::array transform{scale_, translation};
        std::memcpy(p->view.data(), transform.data(), sizeof(transform));
        p->draws[0] = {count, 1, first, base, 0};
    }
}
void DrawPlan::scalar(VkBuffer instances, VkBuffer indices, std::span<const std::byte, 128> view, unsigned first,
                      unsigned count, unsigned capacity, unsigned skip, unsigned indexCount) {
    const auto tail = std::min(count, capacity - first);
    if (auto* p = add({Pipeline::scalar, instances, indices, 0, 0, VK_INDEX_TYPE_UINT16, clip_, {}, count > tail})) {
        std::memcpy(p->view.data(), view.data(), view.size_bytes());
        p->draws[0] = {indexCount - skip, tail, skip, 0, first};
        p->draws[1] = {indexCount - skip, count - tail, skip, 0, 0};
    }
}
} // namespace procglass
