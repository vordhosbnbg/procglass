#include "app/PresentDamage.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace procglass {
VkRect2D intersectArea(VkRect2D rect, VkRect2D area) {
    const auto left = std::max(rect.offset.x, area.offset.x);
    const auto top = std::max(rect.offset.y, area.offset.y);
    const auto right = std::min(rect.offset.x + int(rect.extent.width), area.offset.x + int(area.extent.width));
    const auto bottom = std::min(rect.offset.y + int(rect.extent.height), area.offset.y + int(area.extent.height));
    return {{left, top}, {unsigned(std::max(0, right - left)), unsigned(std::max(0, bottom - top))}};
}

unsigned clipClears(std::span<VkClearRect> rects, VkRect2D area) {
    unsigned count = 0;
    for (auto clear : rects) {
        clear.rect = intersectArea(clear.rect, area);
        if (clear.rect.extent.width && clear.rect.extent.height)
            rects[count++] = clear;
    }
    return count;
}

unsigned framebufferDamage(std::span<const ImVec4> logical, const ImDrawData& draw, VkExtent2D extent,
                           std::span<VkRectLayerKHR> pixels) {
    const auto scale = draw.FramebufferScale;
    const auto origin = draw.DisplayPos;
    constexpr auto maxOffset = std::numeric_limits<std::int32_t>::max();
    if (logical.size() > pixels.size() || !extent.width || !extent.height || extent.width > maxOffset ||
        extent.height > maxOffset || !(scale.x > 0) || !(scale.y > 0) ||
        std::round(double(draw.DisplaySize.x) * scale.x) != extent.width ||
        std::round(double(draw.DisplaySize.y) * scale.y) != extent.height)
        return 0;
    const auto edge = [](double position, double offset, double scale, double extent, auto round) {
        return static_cast<std::int32_t>(std::clamp(round((position - offset) * scale), 0., extent));
    };
    unsigned count = 0;
    for (const auto& r : logical) {
        if (!std::isfinite(r.x - origin.x) || !std::isfinite(r.y - origin.y) || !std::isfinite(r.z - origin.x) ||
            !std::isfinite(r.w - origin.y) || r.x >= r.z || r.y >= r.w)
            return 0;
        const auto left = edge(r.x, origin.x, scale.x, extent.width, [](double x) { return std::floor(x); });
        const auto top = edge(r.y, origin.y, scale.y, extent.height, [](double y) { return std::floor(y); });
        const auto right = edge(r.z, origin.x, scale.x, extent.width, [](double x) { return std::ceil(x); });
        const auto bottom = edge(r.w, origin.y, scale.y, extent.height, [](double y) { return std::ceil(y); });
        if (right > left && bottom > top)
            pixels[count++] = {{left, top}, {unsigned(right - left), unsigned(bottom - top)}, 0};
    }
    return count;
}
} // namespace procglass
