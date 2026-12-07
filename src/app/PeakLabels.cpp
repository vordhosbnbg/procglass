#include "app/PeakLabels.hpp"
#include "app/FrameWork.hpp"
#include <cstdio>

namespace procglass {
const ChartPeaks& PeakLabelCache::rank(std::span<const PeakSeries> series) {
    IM_ASSERT(series.size() <= inputs_.size());
    bool changed = sourceCount_ != series.size();
    sourceCount_ = series.size();
    for (std::size_t i = 0; i < series.size(); ++i) {
        const auto& source = series[i];
        const double scale = std::isfinite(source.limit) && source.limit > 0 ? source.limit : 0.;
        auto& last = inputs_[i];
        if (last.scale == scale && (!scale || std::ranges::equal(last.peaks.entries(), source.peaks.entries())))
            continue;
        last = {source.peaks, scale};
        changed = true;
    }
    if (changed) {
        ranked_ = rankPeakLabels(series);
        if (auto* work = FrameWork::current)
            ++work->peakRankings;
    }
    return ranked_;
}

PeakLabelCache::Label& PeakLabelCache::prepareLabel(unsigned slot, const PeakSeries& series, double value, ImFont& font,
                                                    float em) {
    auto& label = labels_[slot];
    const bool changed = label.prefix != series.label || label.value != value || label.unit != series.unit;
    if (changed) {
        // Both hardware and workload series have static names.
        label.prefix = series.label;
        label.value = value;
        label.unit = series.unit;
        const auto number = formatValue(value, series.unit);
        std::snprintf(label.text.data(), label.text.size(), "%s %s", series.label, number.data());
        if (auto* work = FrameWork::current)
            ++work->peakFormats;
    }
    if (changed || label.font != &font || label.em != em || label.density != font.CurrentRasterizerDensity) {
        label.glyphs.invalidate();
        label.font = &font;
        label.em = em;
        label.density = font.CurrentRasterizerDensity;
        label.width = std::trunc(font.CalcTextSizeA(em, FLT_MAX, 0, label.text.data()).x + .99999f);
        if (auto* work = FrameWork::current)
            ++work->peakMeasures;
    }
    return label;
}

void PeakLabelCache::draw(ImDrawList& draw, ImFont& font, float em, TimeRange range, ImVec2 min, ImVec2 max,
                          std::span<const PeakSeries> series, unsigned count, std::optional<float> cursor) {
    if (!count || max.x <= min.x || max.y <= min.y)
        return;
    const auto& ranked = rank(series);
    const float pad = std::max(2.f, em * .15f), gap = std::max(3.f, em * .28f);
    struct Box {
        ImVec2 a, b;
    };
    std::array<Box, ChartPeaks::limit> placed{};
    unsigned used{};
    const auto background = ImGui::GetColorU32(ImGuiCol_PopupBg) | IM_COL32_A_MASK;
    unsigned slot = 0;
    for (const auto& peak : ranked.entries(count)) {
        const auto& s = series[peak.series];
        const float x =
            min.x + (max.x - min.x) * double((peak.time - range.begin).count()) / (range.end - range.begin).count();
        const float y = s.bottom - 1 - std::clamp(peak.score, 0., 1.) * (s.bottom - s.top - 1);
        auto& label = prepareLabel(slot++, s, peak.value, font, em);
        const float w = label.width + 2 * pad, h = em + 2 * pad;
        if (w > max.x - min.x || h > max.y - min.y)
            continue;
        auto place = [&](float left, float top) {
            left = std::clamp(left, min.x, max.x - w);
            top = std::clamp(top, min.y, max.y - h);
            Box box{{left, top}, {left + w, top + h}};
            if (cursor && *cursor > left - gap && *cursor < box.b.x + gap)
                return false;
            for (unsigned i = 0; i < used; ++i) {
                const auto& other = placed[i];
                if (box.a.x < other.b.x + pad && other.a.x < box.b.x + pad && box.a.y < other.b.y + pad &&
                    other.a.y < box.b.y + pad)
                    return false;
            }
            placed[used++] = box;
            return true;
        };
        bool fits = false;
        for (auto top : {y - h - gap, y + gap, min.y, max.y - h}) {
            if (place(x + gap, top) || place(x - w - gap, top)) {
                fits = true;
                break;
            }
            // Clustered peaks sometimes share a pixel. Try either side of an earlier label.
            for (unsigned i = 0; i < used; ++i)
                if (place(placed[i].b.x + 2 * pad, top) || place(placed[i].a.x - w - 2 * pad, top)) {
                    fits = true;
                    break;
                }
            if (fits)
                break;
        }
        if (!fits)
            continue;
        const auto& box = placed[used - 1];
        draw.AddLine({x, y}, {std::clamp(x, box.a.x, box.b.x), std::clamp(y, box.a.y, box.b.y)}, s.color);
        draw.AddCircleFilled({x, y}, pad, s.color, 8);
        draw.AddRectFilled(box.a, box.b, background, pad);
        label.glyphs.draw(draw, font, em, {box.a.x + pad, box.a.y + pad}, ImGui::GetColorU32(ImGuiCol_Text),
                          label.text.data());
    }
    if (auto* work = FrameWork::current) {
        work->peakCacheBytes += sizeof(*this);
        for (const auto& label : labels_)
            work->peakCacheBytes += label.glyphs.reservedBytes();
    }
}
} // namespace procglass
