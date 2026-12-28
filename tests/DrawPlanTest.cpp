#include "app/DrawPlan.hpp"
#include "app/PresentDamage.hpp"
#include <limits>
#include <type_traits>

using procglass::DrawPlan;
namespace {
template <class Handle> Handle testHandle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<Handle>)
        return reinterpret_cast<Handle>(value);
    else
        return static_cast<Handle>(value);
}
bool movedReadout(DrawPlan& plan, const ImDrawData& data) {
    const auto buffer = testHandle<VkBuffer>(1);
    const auto texture = testHandle<VkDescriptorSet>(2);
    const auto add = [&](unsigned glyphs, ImVec2 shift) {
        plan.begin(data);
        if (!plan.clip({-12, 5, 320, 41}))
            return false;
        // A shorter reading moves its indices forward in the same resident arena.
        const VkDeviceSize rowBase = 256 * 1024;
        plan.mesh(buffer, rowBase, buffer, rowBase + glyphs * 4 * sizeof(ImDrawVert), texture, plan.translation(shift),
                  glyphs * 6, 0, 0);
        return plan.valid();
    };
    if (!add(12, {}))
        return false;
    const auto first = plan.bindings.front();
    const auto old = plan.params.front();
    if (!add(8, {-0.41f, 0}) || plan.bindings.front() != first)
        return false;
    const auto& draw = plan.params.front().draws.front();
    return draw.indexCount == 48 && draw.firstIndex == (256 * 1024 + 8 * 4 * sizeof(ImDrawVert)) / sizeof(ImDrawIdx) &&
           old.view != plan.params.front().view &&
           draw.vertexOffset * sizeof(ImDrawVert) + first.vertices == 256 * 1024 &&
           first.clip == std::array<int, 4>{0, 6, 400, 45};
}
bool wrappedSeries(DrawPlan& plan, const ImDrawData& data) {
    const auto instances = testHandle<VkBuffer>(3), indices = testHandle<VkBuffer>(4);
    std::array<std::byte, 128> view{};
    const auto add = [&](unsigned start, unsigned count, unsigned skip) {
        plan.begin(data);
        if (!plan.clip({0, 0, 300, 75}))
            return false;
        plan.scalar(instances, indices, view, start, count, 4096, skip, 42);
        return plan.valid();
    };
    if (!add(4093, 7, 0))
        return false;
    const auto bindings = plan.bindings.front();
    const auto wrap = plan.params.front().draws;
    if (wrap[0].firstInstance != 4093 || wrap[0].instanceCount != 3 || wrap[1].firstInstance != 0 ||
        wrap[1].instanceCount != 4 || wrap[1].indexCount != 42)
        return false;
    if (!bindings.wraps || !add(4094, 5, 6) || plan.bindings.front() != bindings)
        return false;
    if (!add(4093, 3, 0) || plan.bindings.front().wraps || plan.bindings.front() == bindings)
        return false;
    const auto single = plan.bindings.front();
    if (!add(1, 8, 6) || plan.bindings.front() != single)
        return false;
    const auto contiguous = plan.params.front().draws;
    return contiguous[0].firstInstance == 1 && contiguous[0].instanceCount == 8 && contiguous[0].firstIndex == 6 &&
           contiguous[0].indexCount == 36 && !contiguous[1].instanceCount;
}
bool fractionalViewport(DrawPlan& plan) {
    ImDrawData data;
    data.DisplaySize = {1129, 600};
    data.FramebufferScale = {1411.f / 1129, 1.25f};
    plan.begin(data);
    // The pinned ImGui Vulkan backend truncates the float product to a whole-pixel viewport.
    if (plan.viewport != std::array<unsigned, 2>{1410, 750})
        return false;
    const auto buffer = testHandle<VkBuffer>(1);
    const auto append = [&](DrawPlan::Clip source) {
        if (!plan.clip({.4f, 0, 1200, 600}, source))
            return -1;
        plan.mesh(buffer, 0, buffer, 0, testHandle<VkDescriptorSet>(2), plan.translation(), 6, 0, 0);
        return plan.bindings.back().clip[2];
    };
    if (append(DrawPlan::Clip::chart) != 1410 || append(DrawPlan::Clip::imgui) != 1409)
        return false;
    // At this scale the attachment has one more column than the rasterized viewport.
    DrawPlan::CanvasRects canvas;
    return plan.clip({0, 0, 1129, 600}) && plan.clearGrid({0, 0, 1129, 600}, IM_COL32_WHITE) &&
           plan.grids.front().right == 1410 && plan.canvasRects({1411, 750}, canvas) == 1 &&
           canvas[0].rect.offset.x == 1410 && canvas[0].rect.extent.width == 1;
}

bool gridCoverage(DrawPlan& plan) {
    ImDrawData data;
    data.DisplayPos = {20, 10};
    data.DisplaySize = {16, 12};
    data.FramebufferScale = {1.25f, 1.25f};
    plan.begin(data);
    constexpr auto ink = IM_COL32(1, 2, 3, 255);
    constexpr ImVec4 first{21, 11, 33, 15};
    const auto buffer = testHandle<VkBuffer>(1);
    const auto mesh = [&] {
        plan.mesh(buffer, 0, buffer, 0, testHandle<VkDescriptorSet>(2), plan.translation(), 6, 0, 0);
    };
    if (!plan.clip({20, 10, 36, 22}) || plan.clearGrid(first, IM_COL32(1, 2, 3, 254)) || !plan.clearGrid(first, ink))
        return false;
    mesh();
    if (plan.clearGrid({22, 14, 30, 18}, ink) || !plan.clip({24, 16, 36, 21}) ||
        !plan.clearGrid({20, 16, 40, 30}, IM_COL32_WHITE))
        return false;
    mesh();
    if (plan.grids.size() != 2 || plan.grids[0] != DrawPlan::GridClear{2, 2, 16, 6, ink, 0} ||
        plan.grids[1] != DrawPlan::GridClear{5, 8, 20, 13, IM_COL32_WHITE, 1})
        return false;
    // Every pixel must have exactly one background, including the gutters between rows.
    DrawPlan::CanvasRects canvas;
    const auto count = plan.canvasRects({20, 15}, canvas);
    std::array<unsigned, 20 * 15> hits{};
    const auto cover = [&](VkClearRect clear) {
        const auto [pos, size] = clear.rect;
        if (pos.x < 0 || pos.y < 0 || !size.width || !size.height || pos.x + size.width > 20 ||
            pos.y + size.height > 15 || clear.baseArrayLayer || clear.layerCount != 1)
            return false;
        for (unsigned y = 0; y < size.height; ++y)
            for (unsigned x = 0; x < size.width; ++x)
                ++hits[(pos.y + y) * 20 + pos.x + x];
        return true;
    };
    for (unsigned i = 0; i < count; ++i)
        if (!cover(canvas[i]))
            return false;
    for (const auto& grid : plan.grids)
        if (!cover(grid.rect()))
            return false;
    for (const auto hit : hits)
        if (hit != 1)
            return false;
    // Clip through both plots and the gutter, leaving the old margins untouched.
    hits.fill(0);
    constexpr VkRect2D area{{1, 4}, {14, 6}};
    auto total = count;
    for (const auto& grid : plan.grids)
        canvas[total++] = grid.rect();
    const auto kept = procglass::clipClears(std::span(canvas).first(total), area);
    for (unsigned i = 0; i < kept; ++i)
        if (!cover(canvas[i]))
            return false;
    for (unsigned y = 0; y < 15; ++y)
        for (unsigned x = 0; x < 20; ++x)
            if (hits[y * 20 + x] != unsigned(x >= 1 && x < 15 && y >= 4 && y < 10))
                return false;
    data.FramebufferScale = {.75f, 1.f};
    plan.begin(data);
    return plan.grids.empty() && plan.clip({20, 10, 36, 22}) && !plan.clearGrid(first, ink);
}

bool scrollHistory() {
    using procglass::ScrollFrame;
    std::array<ScrollFrame, 3> images{};
    ScrollFrame current{{{11, 3}, {70, 40}}, 12, 4};
    // Each image must first receive the new reading, regardless of presentation order.
    for (auto& image : images) {
        if (current.canReuse(image))
            return false;
        image = current;
    }
    ++current.numbers;
    for (auto& image : images) {
        if (current.canReuse(image))
            return false;
        image = current;
        if (!current.canReuse(image))
            return false;
    }
    auto other = current;
    ++other.layout;
    if (current.canReuse(other))
        return false;
    other = current;
    ++other.area.offset.x;
    return !current.canReuse(other) && !current.canReuse({}) && !ScrollFrame{}.canReuse({});
}

bool fractionalDamage() {
    ImDrawData data;
    data.DisplayPos = {20, 10};
    data.DisplaySize = {1129, 600};
    data.FramebufferScale = {1411.f / 1129, 1.25f};
    constexpr VkExtent2D extent{1411, 750};
    std::array logical{ImVec4{20.5f, 10.9f, 81.1f, 16.8f}, ImVec4{19, 600, 1151, 611}, ImVec4{5, -12, 10, 0}};
    std::array<VkRectLayerKHR, 3> pixels;
    const auto convert = [&](VkExtent2D size) { return procglass::framebufferDamage(logical, data, size, pixels); };
    if (convert(extent) != 2 || pixels[0].offset.x != 0 || pixels[0].offset.y != 1 || pixels[0].extent.width != 77 ||
        pixels[0].extent.height != 8 || pixels[0].layer != 0 || pixels[1].offset.x != 0 || pixels[1].offset.y != 737 ||
        pixels[1].extent.width != 1411 || pixels[1].extent.height != 13)
        return false;
    if (convert({1410, 750}) || procglass::framebufferDamage(logical, data, extent, std::span(pixels).first(2)))
        return false;
    logical[2].x = std::numeric_limits<float>::quiet_NaN();
    return convert(extent) == 0;
}

} // namespace
int main() {
    ImDrawData data;
    data.DisplaySize = {800, 600};
    data.FramebufferScale = {1.25f, 1.25f};
    DrawPlan plan;
    return movedReadout(plan, data) && wrappedSeries(plan, data) && fractionalViewport(plan) && gridCoverage(plan) &&
                   scrollHistory() && fractionalDamage()
               ? 0
               : 1;
}
