#include "app/CpuStackView.hpp"
#include "app/FrameWork.hpp"
#include "app/Typography.hpp"
#include <cmath>

namespace procglass {
namespace {
std::array<ImU32, 4> stackPalette(const PlotPalette& colors, float opacity) {
    const auto& cpu = colors.series(Resource::cpu);
    const auto alpha = [opacity](ImU32 color, float a) {
        return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(255 * opacity * a) << IM_COL32_A_SHIFT);
    };
    return {alpha(cpu.primary, .9f), alpha(cpu.secondary, .85f), alpha(cpu.primary, .51f), alpha(cpu.secondary, .54f)};
}
} // namespace

std::optional<unsigned> coreAt(const StackSpan& span, const CpuStackHistory& history, float height, float fromBottom) {
    const auto values = history.values(span.peak);
    if (values.size() > 12) {
        const auto unit = (height - 1) / (span.peak.online * CpuStackHistory::full);
        unsigned total = 0;
        for (unsigned id = 0; id < values.size(); ++id) {
            if (!values[id] || values[id] == CpuStackHistory::offline)
                continue;
            total += values[id];
            if (fromBottom <= total * unit)
                return id;
        }
    }
    return {};
}

void writeCpuStack(TooltipText& out, const StackSpan* span, const CpuStackHistory& history, std::optional<unsigned> hit,
                   const PlotPalette& colors, float opacity, Milliseconds time) {
    if (!span) {
        out.line(out.normal, "No complete CPU observation at %.3f s", time.count() / 1000.);
        return;
    }
    const auto& frame = span->peak;
    const auto values = history.values(frame);
    const auto palette = stackPalette(colors, opacity);
    out.technical = true;
    out.line(out.normal, "%.3f–%.3f s   %.1f%% busy", frame.begin.count() / 1000., frame.end.count() / 1000.,
             frame.machineFraction() * 100);
    const auto describe = [&](unsigned id) {
        out.line(palette[id % palette.size()] | IM_COL32_A_MASK, "CPU %u", id);
        out.sameLine();
        if (values[id] == CpuStackHistory::offline)
            out.line(out.muted, "offline");
        else
            out.line(out.normal, "%.1f%%", 100. * values[id] / CpuStackHistory::full);
    };
    if (values.size() <= 12) {
        for (unsigned id = 0; id < values.size(); ++id)
            describe(id);
    } else {
        out.line(out.normal, "%u online CPUs", frame.online);
        if (hit)
            describe(*hit);
    }
}

void inspectCpuStack(const StackSpan* span, const CpuStackHistory& history, ImVec2 origin, ImVec2 size,
                     const PlotPalette& colors, float opacity, Milliseconds time) {
    const float mouse = ImGui::GetIO().MousePos.y, bottom = origin.y + size.y;
    if (size.y <= 1 || mouse < origin.y || mouse >= bottom || !ImGui::BeginTooltip())
        return;
    TooltipText out;
    writeCpuStack(out, span, history, span ? coreAt(*span, history, size.y, bottom - mouse) : std::nullopt, colors,
                  opacity, time);
    ImGui::EndTooltip();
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
