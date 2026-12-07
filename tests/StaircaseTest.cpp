#include "app/Staircase.hpp"
#include <cstdio>
#include <imgui_internal.h>

using namespace procglass;
using namespace std::chrono_literals;

namespace {
void reference(ImDrawList& draw, PlotParts<PlotSpan> spans, TimeRange range, ImVec2 origin, ImVec2 size, double limit,
               ImU32 stroke, ImU32 fill) {
    const double scale = double(size.x) / (range.end - range.begin).count();
    const float bottom = origin.y + size.y;
    Milliseconds previous{};
    float last = noReading;
    for (auto part : spans.parts)
        for (const auto& span : part) {
            const float a = origin.x + scale * (std::max(span.begin, range.begin) - range.begin).count();
            const float b = origin.x + scale * (std::min(span.end, range.end) - range.begin).count();
            const float y = bottom - 1 - std::clamp(span.peak / limit, 0., 1.) * (size.y - 1);
            draw.AddRectFilled({a, y}, {b, bottom}, fill);
            if (previous == span.begin && std::isfinite(last))
                draw.AddLine({a, last}, {a, y}, stroke, 1.3f);
            draw.AddLine({a, y}, {b, y}, stroke, 1.3f);
            previous = span.end;
            last = y;
        }
}

bool sameTriangles(const ImDrawList& a, const ImDrawList& b) {
    if (a.VtxBuffer.Size != b.VtxBuffer.Size || a.IdxBuffer.Size != b.IdxBuffer.Size)
        return false;
    for (int i = 0; i < a.VtxBuffer.Size; ++i) {
        const auto& x = a.VtxBuffer[i];
        const auto& y = b.VtxBuffer[i];
        if (x.pos.x != y.pos.x || x.pos.y != y.pos.y || x.uv.x != y.uv.x || x.uv.y != y.uv.y || x.col != y.col)
            return false;
    }
    int ac = 0, bc = 0;
    for (unsigned i = 0; i < static_cast<unsigned>(a.IdxBuffer.Size); ++i) {
        while (i >= a.CmdBuffer[ac].IdxOffset + a.CmdBuffer[ac].ElemCount)
            ++ac;
        while (i >= b.CmdBuffer[bc].IdxOffset + b.CmdBuffer[bc].ElemCount)
            ++bc;
        if (a.IdxBuffer[i] + a.CmdBuffer[ac].VtxOffset != b.IdxBuffer[i] + b.CmdBuffer[bc].VtxOffset)
            return false;
    }
    return true;
}
} // namespace

int main() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1800, 480};
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    unsigned char* atlas;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&atlas, &width, &height);
    std::vector<PlotSpan> spans;
    for (int i = 0; i < 4400; ++i)
        if (i % 67 > 2)
            spans.push_back({i * 97ms, (i + 1) * 97ms, double((i / 3 * 37) % 109)});
    const std::span data(spans);
    const PlotParts<PlotSpan> parts{{data.first(2011), data.subspan(2011)}};
    const TimeRange range{spans.front().begin + 7ms, spans.back().end - 63ms};
    bool ok = true;
    for (float phase : {0.f, .25f, .5f, .75f, 1.f})
        for (float fringe : {.8f, 1.f, 1.5f})
            for (bool aa : {false, true}) {
                ImGui::NewFrame();
                auto& a = *ImGui::GetBackgroundDrawList();
                auto& b = *ImGui::GetForegroundDrawList();
                if (!aa) {
                    a.Flags &= ~ImDrawListFlags_AntiAliasedLines;
                    b.Flags &= ~ImDrawListFlags_AntiAliasedLines;
                }
                a._FringeScale = b._FringeScale = fringe;
                const ImVec2 origin{24.375f - phase, 12.25f}, size{1427.8125f, 67.625f};
                for (auto fill : {IM_COL32(29, 190, 126, 64), IM_COL32(29, 190, 126, 0)}) {
                    constexpr auto stroke = IM_COL32(101, 227, 171, 221);
                    reference(a, parts, range, origin, size, 96.5, stroke, fill);
                    drawStaircase(b, parts, range, origin, size, 96.5, stroke, fill);
                }
                if (!sameTriangles(a, b)) {
                    std::fprintf(stderr, "Staircase triangle mismatch at phase %g, fringe %g, AA %d\n", phase, fringe,
                                 aa);
                    ok = false;
                }
                ImGui::Render();
            }
    ImGui::DestroyContext();
    return ok ? 0 : 1;
}
