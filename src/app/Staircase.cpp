#include "app/Staircase.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <imgui_internal.h>

namespace procglass {
namespace {
constexpr float thickness = 1.3f;
constexpr std::array<unsigned, 18> strokeIndices{5, 1, 2, 2, 6, 5, 5, 1, 0, 0, 4, 5, 6, 2, 3, 3, 7, 6};

// ImGui's open, thick AA stroke has four vertices at each end. Keeping the two endpoints
// independent preserves the butt ends and translucent overlap of separately drawn steps.
template <bool horizontal> void writeStroke(ImDrawList& draw, ImVec2 a, ImVec2 b, ImU32 ink, float inner, float outer) {
    a.x += .5f;
    a.y += .5f;
    b.x += .5f;
    b.y += .5f;
    float normal = horizontal ? a.x - b.x : b.y - a.y;
    const auto length2 = normal * normal;
    if (length2 > 0)
        normal *= ImRsqrt(length2);
    // The pinned ImGui tessellator applies its join-normal correction at the final point,
    // even on a two-point stroke. The small difference can change fringe pixel rounding.
    float last = normal;
    if (normal * normal > 0.000001f)
        last *= std::min(100.f, 1.f / (normal * normal));
    const auto base = draw._VtxCurrentIdx;
    for (unsigned i = 0; i < strokeIndices.size(); ++i)
        draw._IdxWritePtr[i] = static_cast<ImDrawIdx>(base + strokeIndices[i]);
    draw._IdxWritePtr += strokeIndices.size();
    const auto uv = draw._Data->TexUvWhitePixel;
    const auto transparent = ink & ~IM_COL32_A_MASK;
    auto end = [&](ImVec2 center, float n) {
        const auto vertex = [&](float offset, ImU32 color) {
            auto pos = center;
            if constexpr (horizontal)
                pos.y += offset;
            else
                pos.x += offset;
            *draw._VtxWritePtr++ = {pos, uv, color};
        };
        vertex(n * outer, transparent);
        vertex(n * inner, ink);
        vertex(-n * inner, ink);
        vertex(-n * outer, transparent);
    };
    end(a, normal);
    end(b, last);
    draw._VtxCurrentIdx += 8;
}
} // namespace

void drawDashedStaircase(ImDrawList& draw, const ChartView& spans, TimeRange range, ImVec2 origin, ImVec2 size,
                         double limit, ImU32 stroke) {
    constexpr float period = 8, ink = 5;
    if (range.end <= range.begin || !(limit > 0) || size.y <= 1)
        return;
    const auto dash = [&](float begin, float end, float axis, float base, bool horizontal) {
        for (auto x = base + period * std::floor((begin - base + .5f) / period) - .5f; x < end; x += period) {
            const auto left = std::max(begin, x), right = std::min(end, x + ink);
            if (left < right)
                draw.AddLine(horizontal ? ImVec2{left, axis} : ImVec2{axis, left},
                             horizontal ? ImVec2{right, axis} : ImVec2{axis, right}, stroke, thickness);
        }
    };
    const auto xAt = [&](Milliseconds t) {
        return origin.x + size.x * (std::clamp(t, range.begin, range.end) - range.begin) / (range.end - range.begin);
    };
    Milliseconds previousEnd{};
    float previousY = noReading;
    for (auto part : spans.parts)
        for (const auto& span : part) {
            const auto x = xAt(span.begin);
            const float y = origin.y + (size.y - 1) * (1 - std::clamp(span.peak / limit, 0., 1.));
            if (previousEnd == span.begin && std::isfinite(previousY))
                dash(std::min(y, previousY), std::max(y, previousY), x, origin.y, false);
            dash(x, xAt(span.end), y, origin.x, true);
            previousEnd = span.end;
            previousY = y;
        }
}

void drawStaircase(ImDrawList& draw, const ChartView& spans, TimeRange range, ImVec2 origin, ImVec2 size, double limit,
                   ImU32 stroke, ImU32 fill) {
    if (((stroke | fill) & IM_COL32_A_MASK) == 0 || !(limit > 0) || !std::isfinite(limit) || range.end <= range.begin)
        return;
    const double pixelsPerMs = double(size.x) / (range.end - range.begin).count();
    const float bottom = origin.y + size.y;
    const bool filled = fill & IM_COL32_A_MASK;
    const bool batch =
        (stroke & IM_COL32_A_MASK) && (draw.Flags & ImDrawListFlags_AntiAliasedLines) && thickness > draw._FringeScale;
    const float inner = (thickness - draw._FringeScale) * .5f, outer = inner + draw._FringeScale;
    Milliseconds previousEnd{};
    float previousY = noReading;
    for (auto part : spans.parts) {
        while (!part.empty()) {
            // Reserve in bounded groups so a 16-bit index buffer can move to a new vertex offset.
            const auto group = part.first(std::min<std::size_t>(part.size(), 128));
            part = part.subspan(group.size());
            const int count = static_cast<int>(group.size());
            if (batch)
                draw.PrimReserve(count * (36 + (filled ? 6 : 0)), count * (16 + (filled ? 4 : 0)));
            int gaps = 0;
            for (const auto& span : group) {
                const float left = origin.x + pixelsPerMs * (std::max(span.begin, range.begin) - range.begin).count();
                const float right = origin.x + pixelsPerMs * (std::min(span.end, range.end) - range.begin).count();
                const float y = bottom - 1 - std::clamp(span.peak / limit, 0., 1.) * (size.y - 1);
                const bool join = previousEnd == span.begin && std::isfinite(previousY);
                if (batch) {
                    if (filled)
                        draw.PrimRect({left, y}, {right, bottom}, fill);
                    if (join)
                        writeStroke<false>(draw, {left, previousY}, {left, y}, stroke, inner, outer);
                    else
                        ++gaps;
                    writeStroke<true>(draw, {left, y}, {right, y}, stroke, inner, outer);
                } else {
                    if (filled)
                        draw.AddRectFilled({left, y}, {right, bottom}, fill);
                    if (join)
                        draw.AddLine({left, previousY}, {left, y}, stroke, thickness);
                    draw.AddLine({left, y}, {right, y}, stroke, thickness);
                }
                previousEnd = span.end;
                previousY = y;
            }
            if (batch && gaps)
                draw.PrimUnreserve(gaps * 18, gaps * 8);
        }
    }
}
} // namespace procglass
