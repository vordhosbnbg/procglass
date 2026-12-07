#pragma once

#include "app/ChartPeaks.hpp"
#include "app/FrameWork.hpp"
#include "app/PlotDeque.hpp"
#include "core/HardwareHistory.hpp"

namespace procglass {
// Index equal-valued runs in capture time. Each input contributes at most its start and an observed
// gauge endpoint. Only the leading and trailing runs can change after the index has been published.
class HardwarePeaks {
  public:
    [[nodiscard]] const ChartPeaks& labels() const {
        return labels_;
    }
    void reset() {
        if (synced_)
            *this = {};
    }

    template <class T> void prepare(const IntervalRing<T>& ring, Metric metric, std::size_t slot, TimeRange range) {
        const PlotParts full{ring.intervals()};
        if (full.empty()) {
            reset();
            return;
        }
        const auto start = ring.serialOf(full[0]);
        const auto finish = start + full.size() - 1;
        const bool changed = finish != synced_ || start != oldest_ || full[0].begin != oldestBegin_;
        auto dirtyTail = std::numeric_limits<std::uint64_t>::max();
        bool dirtyHead = false;
        if (changed) {
            if (!synced_ || start > synced_) {
                // A slow reader can miss the entire previous retention window.
                runs_.clear();
                blocks_.clear();
                base_ = 0;
                synced_ = start - 1;
                queried_ = false;
                FrameWork::scan();
            } else if (start != oldest_ || full[0].begin != oldestBegin_) {
                expire(start * 2, full[0].begin);
                dirtyHead = true;
            }
            oldest_ = start;
            oldestBegin_ = full[0].begin;
            if (finish != synced_) {
                const auto past = base_ + runs_.view().size();
                dirtyTail = past ? past - 1 : 0;
                const auto from = static_cast<std::size_t>(synced_ + 1 - start);
                if (auto* work = FrameWork::current)
                    work->peakReadings += full.size() - from;
                for (auto i = from; i < full.size(); ++i) {
                    const auto& item = full[i];
                    const double value = item.value(metric, slot);
                    if (!std::isfinite(value))
                        continue;
                    const auto id = (start + i) * 2;
                    append(id, item.begin, item.end, value, ring.capacity() * 2);
                    const double endpoint = item.endValue(metric, slot);
                    if (std::isfinite(endpoint) && endpoint != value)
                        append(id + 1, item.end, item.end, endpoint, ring.capacity() * 2);
                }
                synced_ = finish;
            }
        }
        select(range, static_cast<unsigned>(metric), dirtyHead, dirtyTail);
    }

  private:
    struct Run {
        Milliseconds begin, end;
        double value;
        std::uint64_t first, last;
    };
    static constexpr unsigned blockSize = 32;
    struct Block {
        std::uint64_t number{std::numeric_limits<std::uint64_t>::max()};
        ChartPeaks peaks;
    };
    void append(std::uint64_t event, Milliseconds begin, Milliseconds end, double value, std::size_t limit);
    void expire(std::uint64_t first, Milliseconds begin);
    void select(TimeRange range, unsigned series, bool dirtyHead, std::uint64_t dirtyTail);
    static void consider(PlotParts<Run> runs, std::size_t i, unsigned series, ChartPeaks& peaks);
    const ChartPeaks& block(PlotParts<Run> runs, std::size_t i, unsigned series);

    PlotDeque<Run> runs_;
    std::vector<Block> blocks_;
    ChartPeaks labels_;
    std::uint64_t base_{}, synced_{}, oldest_{}, from_{}, past_{};
    Milliseconds oldestBegin_{};
    bool queried_{};
};
} // namespace procglass
