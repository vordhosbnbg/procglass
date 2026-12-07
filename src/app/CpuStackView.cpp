#include "app/CpuStackView.hpp"
#include "app/FrameWork.hpp"
#include "app/Typography.hpp"
#include <cmath>

namespace procglass {
namespace {
void describeStack(const CpuStackFrame& frame, std::span<const std::uint8_t> values, std::optional<unsigned> hit,
                   const std::array<ImU32, 4>& palette) {
    ImGui::BeginTooltip();
    {
        ValueFont font;
        ImGui::Text("%.3f–%.3f s   %.1f%% busy", frame.begin.count() / 1000., frame.end.count() / 1000.,
                    frame.machineFraction() * 100);
        auto describe = [&](unsigned id) {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(palette[id % palette.size()]), "CPU %u", id);
            ImGui::SameLine();
            if (values[id] == CpuStackHistory::offline)
                ImGui::TextDisabled("offline");
            else
                ImGui::Text("%.1f%%", 100. * values[id] / CpuStackHistory::full);
        };
        if (values.size() <= 12) {
            for (unsigned id = 0; id < values.size(); ++id)
                describe(id);
        } else {
            ImGui::Text("%u online CPUs", frame.online);
            if (hit)
                describe(*hit);
        }
    }
    ImGui::EndTooltip();
}
std::array<ImU32, 4> stackPalette(const PlotPalette& colors, float opacity) {
    const auto alpha = [opacity](ImU32 color, float a) {
        return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(255 * opacity * a) << IM_COL32_A_SHIFT);
    };
    return {alpha(colors.primary, .9f), alpha(colors.secondary, .85f), alpha(colors.primary, .51f),
            alpha(colors.secondary, .54f)};
}
} // namespace

void inspectCpuStack(const StackSpan* span, const CpuStackHistory& history, ImVec2 origin, ImVec2 size,
                     const PlotPalette& colors, float opacity, Milliseconds time) {
    const auto mouse = ImGui::GetIO().MousePos.y;
    const auto bottom = origin.y + size.y;
    if (size.y <= 1 || mouse < origin.y || mouse >= bottom)
        return;
    if (!span) {
        ImGui::SetTooltip("No complete CPU observation at %.3f s", time.count() / 1000.);
        return;
    }
    const auto values = history.values(span->peak);
    const auto unit = (size.y - 1) / (span->peak.online * CpuStackHistory::full);
    std::optional<unsigned> hit;
    if (values.size() > 12) {
        unsigned total = 0;
        for (unsigned id = 0; id < values.size(); ++id) {
            if (!values[id] || values[id] == CpuStackHistory::offline)
                continue;
            total += values[id];
            if (bottom - mouse <= total * unit) {
                hit = id;
                break;
            }
        }
    }
    describeStack(span->peak, values, hit, stackPalette(colors, opacity));
}

void drawCpuStack(ImDrawList& draw, ChartPainter* painter, const CpuStackPlot& plot, const CpuStackHistory& history,
                  TimeRange range, ImVec2 origin, ImVec2 size, const PlotPalette& colors, float opacity) {
    if (size.y <= 1)
        return;
    const auto palette = stackPalette(colors, opacity);
    const float density = ImGui::GetIO().DisplayFramebufferScale.y;
    if (painter && painter->queueStack(plot, history, range, {origin, size, density, palette}, draw))
        return;
    TraceChartVertices trace(draw.VtxBuffer.Size);
    const float bottom = origin.y + size.y;
    const float scaleX = size.x / (range.end - range.begin).count();
    for (auto part : plot.parts())
        for (const auto& span : part) {
            const float left = origin.x + scaleX * (std::max(range.begin, span.begin) - range.begin).count();
            const float right = origin.x + scaleX * (std::min(range.end, span.end) - range.begin).count();
            const auto values = history.values(span.peak);
            const float heightPerUnit = (size.y - 1) / (span.peak.online * CpuStackHistory::full);
            unsigned total = 0;
            float previousPixels = 0;
            for (unsigned id = 0; id < values.size(); ++id) {
                const unsigned v = values[id];
                if (!v || v == CpuStackHistory::offline)
                    continue;
                total += v;
                const float height = total * heightPerUnit;
                // Many cores can share a physical pixel. Submit only visible boundaries.
                const float pixels = std::round(height * density);
                if (pixels > previousPixels) {
                    draw.AddRectFilled({left, bottom - pixels / density}, {right, bottom - previousPixels / density},
                                       palette[id % palette.size()]);
                    previousPixels = pixels;
                }
            }
            const float top = bottom - 1 - total * heightPerUnit;
            draw.AddLine({left, top}, {right, top}, palette[0]);
        }
}
} // namespace procglass
