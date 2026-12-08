#pragma once
#include "app/PlotDeque.hpp"
#include "core/WorkloadTracks.hpp"
#include <bit>

namespace procglass {
// A workload scan can supply all four series. Keep reported zero distinct from missing
// data, and preserve partial coverage independently for each metric.
struct WorkloadInstance {
    std::uint32_t begin, end;
    std::array<float, static_cast<unsigned>(WorkMetric::count)> values;
    std::uint32_t coverage;
};

class WorkloadGeometry {
  public:
    static constexpr unsigned capacity = std::bit_ceil(WorkloadHistory::fastFrameLimit);
    static_assert(sizeof(WorkloadInstance) == 28);

    // All intervals after a successful publication are immutable except the oldest
    // one's begin time. The draw applies that clipping boundary as a uniform.
    template <class Writer> void publish(const IntervalRing<WorkSpan>& history, Writer&& write) {
        const PlotParts all{history.intervals()};
        if (all.empty())
            return;
        const auto first = history.serialOf(all[0]);
        const auto past = first + all.size();
        auto serial = source_ == history.identity() ? std::max(first, next_) : first;
        if (serial == past)
            return;
        std::array<WorkloadInstance, 128> batch;
        while (serial < past) {
            const unsigned slot = serial & (capacity - 1);
            const auto count = std::min<std::size_t>({past - serial, capacity - slot, batch.size()});
            for (std::size_t i = 0; i < count; ++i) {
                const auto& span = all[serial + i - first];
                auto& item = batch[i];
                item.begin = static_cast<std::uint32_t>(span.begin.count());
                item.end = static_cast<std::uint32_t>(span.end.count());
                item.coverage = 0;
                for (unsigned m = 0; m < item.values.size(); ++m) {
                    const auto& value = span.values[m];
                    item.values[m] = static_cast<float>(value.sum);
                    if (value.reported)
                        item.coverage |= 1u << m;
                    if (value.reported < value.expected)
                        item.coverage |= 1u << (m + 4);
                }
            }
            write(slot, std::span<const WorkloadInstance>(batch).first(count));
            serial += count;
        }
        source_ = history.identity();
        next_ = past;
    }

  private:
    std::uint64_t source_{}, next_{};
};
} // namespace procglass
