#include "app/PeakLabels.hpp"
#include "app/FrameWork.hpp"
#include <cstdio>

namespace procglass {
const RankedPeakLabels& PeakLabelCache::rank(std::span<const PeakSeries> series, PeakLabelCounts counts) {
    IM_ASSERT(series.size() <= inputs_.size());
    bool changed = sourceCount_ != series.size() || rankedCounts_ != counts;
    sourceCount_ = series.size();
    rankedCounts_ = counts;
    for (std::size_t i = 0; i < series.size(); ++i) {
        const auto& source = series[i];
        const double scale = std::isfinite(source.limit) && source.limit > 0 ? source.limit : 0.;
        auto& last = inputs_[i];
        if (last.group == source.group() && last.scale == scale &&
            (!scale || std::ranges::equal(last.peaks.entries(), source.peaks.entries())))
            continue;
        last = {source.peaks, scale, source.group()};
        changed = true;
    }
    if (changed) {
        ranked_ = rankPeakLabels(series, counts);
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

PeakLabelCache::Boxes PeakLabelCache::place(const Layout& layout, Milliseconds begin, std::optional<float> cursor,
                                            const std::array<float, RankedPeakLabels::limit>& x) {
    const float pad = std::max(2.f, layout.em * .15f), gap = std::max(3.f, layout.em * .28f);
    const float h = layout.em + 2 * pad;
    const float roundoff = 16 * FLT_EPSILON * std::max({1.f, std::abs(layout.left), std::abs(layout.right)});
    bool reuse = layout == layout_ && cursor.has_value() == layoutCursor_.has_value();
    if (reuse && (begin != layoutBegin_ || cursor != layoutCursor_)) {
        const double travel =
            std::abs(double((begin - layoutBegin_).count()) / layout.span.count()) * (layout.right - layout.left);
        const float pointerTravel = cursor ? std::abs(*cursor - *layoutCursor_) : 0;
        // Treat distances within screen-coordinate rounding error as a possible branch change.
        reuse = travel + pointerTravel + roundoff < clearance_;
    }
    if (!reuse) {
        layout_ = layout;
        layoutBegin_ = begin;
        layoutCursor_ = cursor;
        clearance_ = FLT_MAX;
        placements_.fill({});
        if (auto* work = FrameWork::current)
            ++work->peakPlacements;
    }
    Boxes boxes{};
    for (unsigned i = 0; i < layout.count; ++i) {
        const auto [time, y, w] = layout.anchors[i];
        if (w > layout.right - layout.left || h > layout.bottom - layout.top)
            continue;
        const auto boxAt = [&](Placement choice, bool measure) {
            const bool marker = choice.beside == Placement::marker;
            const auto& base = marker ? boxes[i] : boxes[choice.beside];
            const bool moving = marker || base.moves;
            const float proposed = marker ? (choice.left ? x[i] - w - gap : x[i] + gap)
                                          : (choice.left ? base.min.x - w - 2 * pad : base.max.x + 2 * pad);
            const float limit = layout.right - w;
            const float left = std::clamp(proposed, layout.left, limit);
            if (measure && moving) {
                clearance_ = std::min({clearance_, std::abs(proposed - layout.left), std::abs(proposed - limit)});
            }
            return Box{{left, choice.top}, {left + w, choice.top + h}, moving && proposed == left};
        };
        if (reuse) {
            if (placements_[i].beside != Placement::hidden)
                boxes[i] = boxAt(placements_[i], false);
            continue;
        }
        // Each candidate edge is stationary or moves with the time axis until it reaches a clamp.
        // Include rejected candidates so a higher-priority placement becoming available invalidates the plan.
        const auto fits = [&](unsigned beside, bool left, float top) {
            Placement choice{beside, left, std::clamp(top, layout.top, layout.bottom - h)};
            const auto box = boxAt(choice, true);
            if (cursor) {
                const auto l = box.min.x - gap, r = box.max.x + gap;
                clearance_ = std::min({clearance_, std::abs(*cursor - l), std::abs(*cursor - r)});
                if (*cursor > l && *cursor < r)
                    return false;
            }
            for (unsigned j = 0; j < i; ++j) {
                const auto& other = boxes[j];
                if (placements_[j].beside == Placement::hidden || box.min.y >= other.max.y + pad ||
                    other.min.y >= box.max.y + pad)
                    continue;
                const auto l = other.max.x + pad, r = box.max.x + pad;
                const auto separation = std::min(std::abs(box.min.x - l), std::abs(other.min.x - r));
                if (box.moves != other.moves || (box.moves && separation <= roundoff))
                    clearance_ = std::min(clearance_, separation);
                if (box.min.x < l && other.min.x < r)
                    return false;
            }
            placements_[i] = choice;
            boxes[i] = box;
            return true;
        };
        for (auto top : {y - h - gap, y + gap, layout.top, layout.bottom - h}) {
            if (fits(Placement::marker, false, top) || fits(Placement::marker, true, top))
                break;
            for (unsigned j = 0; j < i; ++j) {
                if (placements_[j].beside != Placement::hidden && (fits(j, false, top) || fits(j, true, top)))
                    break;
            }
            if (placements_[i].beside != Placement::hidden)
                break;
        }
    }
    return boxes;
}

void PeakLabelCache::draw(ImDrawList& draw, ImFont& font, float em, TimeRange range, ImVec2 min, ImVec2 max,
                          std::span<const PeakSeries> series, PeakLabelCounts counts, std::optional<float> cursor,
                          ChartOverlay* overlay, TextMotion motion) {
    const OverlayBrush brush(draw, overlay);
    if ((!counts.chart && !counts.temperature) || max.x <= min.x || max.y <= min.y || range.end <= range.begin)
        return;
    const auto peaks = rank(series, counts).entries();
    const float pad = std::max(2.f, em * .15f);
    Layout layout{min.x, min.y, max.x, max.y, em, range.end - range.begin, {}, static_cast<unsigned>(peaks.size())};
    std::array<float, RankedPeakLabels::limit> x{};
    for (unsigned i = 0; i < peaks.size(); ++i) {
        const auto& peak = peaks[i];
        const auto& s = series[peak.series];
        const auto& label = prepareLabel(i, s, peak.value, font, em);
        x[i] = min.x + (max.x - min.x) * double((peak.time - range.begin).count()) / layout.span.count();
        const float y = s.bottom - 1 - std::clamp(peak.score, 0., 1.) * (s.bottom - s.top - 1);
        layout.anchors[i] = {peak.time, y, label.width + 2 * pad};
    }
    const auto boxes = place(layout, range.begin, cursor, x);
    const auto background = ImGui::GetColorU32(ImGuiCol_PopupBg) | IM_COL32_A_MASK;
    for (unsigned i = 0; i < peaks.size(); ++i) {
        if (placements_[i].beside == Placement::hidden)
            continue;
        const auto& box = boxes[i];
        const auto y = layout.anchors[i].y;
        const auto color = series[peaks[i].series].color;
        brush.line({x[i], y}, {std::clamp(x[i], box.min.x, box.max.x), std::clamp(y, box.min.y, box.max.y)}, color);
        brush.dot({x[i], y}, pad, color);
        brush.box(box.min, box.max, background, pad);
        auto& label = labels_[i];
        brush.text(&font, em, {box.min.x + pad, box.min.y + pad}, ImGui::GetColorU32(ImGuiCol_Text), label.text.data(),
                   box.moves ? motion : TextMotion::fixed, &label.glyphs);
    }
    if (auto* work = FrameWork::current) {
        work->peakCacheBytes += sizeof(*this);
        for (const auto& label : labels_)
            work->peakCacheBytes += label.glyphs.reservedBytes();
    }
}
} // namespace procglass
