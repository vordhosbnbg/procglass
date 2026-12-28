#include "app/DrawPlan.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <imgui_internal.h>

namespace procglass {
namespace {
// Match the pinned ImGui AddLine pixel centre and the two open ends of its
// one-pixel textured stroke. The second normal includes AddPolyline's join
// correction, even for two points. Scaling a cached quad would stretch its AA.
void setLine(DrawPlan::Params& p, const DrawPlan::TexturedLine& line, int base) {
    const ImVec2 a{line.from.x + .5f, line.from.y + .5f};
    const ImVec2 b{line.to.x + .5f, line.to.y + .5f};
    ImVec2 normal{b.y - a.y, a.x - b.x};
    const float inv = ImInvLength(normal, 0.f);
    normal = {normal.x * inv, normal.y * inv};
    const float length2 = normal.x * normal.x + normal.y * normal.y;
    const float fix = length2 > .000001f ? std::min(1.f / length2, 100.f) : 1.f;
    const std::array stroke{a, b, ImVec2{normal.x * 1.5f, normal.y * 1.5f},
                            ImVec2{normal.x * fix * 1.5f, normal.y * fix * 1.5f}};
    std::memcpy(p.view.data() + 4, stroke.data(), sizeof(stroke));
    p.view[12] = static_cast<unsigned>(base) + 1;
}
} // namespace
void DrawPlan::begin(const ImDrawData& data) {
    pos_ = data.DisplayPos;
    size_ = data.DisplaySize;
    framebufferScale_ = data.FramebufferScale;
    viewport = {static_cast<unsigned>(size_.x * framebufferScale_.x),
                static_cast<unsigned>(size_.y * framebufferScale_.y)};
    scale_ = {2 / size_.x, 2 / size_.y};
    bindings.clear();
    params.clear();
    grids.clear();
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
bool DrawPlan::clearGrid(ImVec4 bounds, ImU32 color) {
    // Round inward in the actual (truncated) Vulkan viewport. A one-unit opaque mesh
    // border covers any fraction left over, even when an edge hits a pixel centre.
    if (!valid_ || grids.size() >= gridLimit || (color & IM_COL32_A_MASK) != IM_COL32_A_MASK || viewport[0] < size_.x ||
        viewport[1] < size_.y || !(bounds.x < bounds.z && bounds.y < bounds.w))
        return false;
    const double x = viewport[0] / double(size_.x), y = viewport[1] / double(size_.y);
    const auto left = std::max<double>(clip_[0], std::ceil((bounds.x - pos_.x) * x));
    const auto top = std::max<double>(clip_[1], std::ceil((bounds.y - pos_.y) * y));
    const auto right = std::min<double>(clip_[0] + clip_[2], std::floor((bounds.z - pos_.x) * x));
    const auto bottom = std::min<double>(clip_[1] + clip_[3], std::floor((bounds.w - pos_.y) * y));
    if (right <= left || bottom <= top || (!grids.empty() && top < grids.back().bottom))
        return false;
    grids.push_back({int(left), int(top), int(right), int(bottom), color, bindings.size()});
    return true;
}

unsigned DrawPlan::canvasRects(VkExtent2D extent, CanvasRects& output) const {
    // Accepted grids are ordered, vertically disjoint and inside the scissor.
    unsigned count = 0;
    const auto add = [&](int x, int y, int right, int bottom) {
        if (right > x && bottom > y)
            output[count++] = {{{x, y}, {unsigned(right - x), unsigned(bottom - y)}}, 0, 1};
    };
    int y = 0;
    for (const auto& grid : grids) {
        add(0, y, extent.width, grid.top);
        add(0, grid.top, grid.left, grid.bottom);
        add(grid.right, grid.top, extent.width, grid.bottom);
        y = grid.bottom;
    }
    add(0, y, extent.width, extent.height);
    return count;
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
                    VkDescriptorSet texture, ImVec2 translation, unsigned count, unsigned first, int base,
                    const TexturedLine* line) {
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
        if (line)
            setLine(*p, *line, base);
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
