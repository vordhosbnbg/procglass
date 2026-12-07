#include "app/WorkloadPlot.hpp"

using namespace procglass;
using namespace std::chrono_literals;

namespace {
bool matchesBatch(WorkloadPlot& plot, const IntervalRing<WorkSpan>& history, TimeRange range, bool labels,
                  bool resident) {
    auto visible = plot.prepare(history, range, labels, resident);
    std::array<double, 4> maxima{};
    std::size_t n = 0;
    for (auto part : history.intervals())
        for (const auto& frame : part) {
            if (frame.end <= range.begin || frame.begin >= range.end)
                continue;
            if (n >= visible.size() || &visible[n++] != &frame)
                return false;
            for (unsigned m = 0; m < maxima.size(); ++m)
                maxima[m] = std::max(maxima[m], frame.values[m].sum);
        }
    if (n != visible.size())
        return false;
    for (unsigned m = 0; m < maxima.size(); ++m) {
        const auto metric = static_cast<WorkMetric>(m);
        if (plot.maximum(metric) != maxima[m])
            return false;
        ChartPeaks reference;
        if (labels && (resident || metric != WorkMetric::resident)) {
            PeakFinder finder(range, reference);
            for (auto part : history.intervals())
                for (const auto& frame : part) {
                    const auto& value = frame[metric];
                    finder.observe(frame.begin, frame.end, value.reported ? value.sum : noReading);
                }
            finder.finish();
        }
        auto expected = reference.entries(), actual = plot.peaks(metric).entries();
        if (expected.size() != actual.size())
            return false;
        for (unsigned j = 0; j < actual.size(); ++j)
            if (actual[j].time != expected[j].time || actual[j].value != expected[j].value)
                return false;
    }
    return true;
}
} // namespace

int main() {
    IntervalRing<WorkSpan> history(76);
    WorkloadPlot plot;
    Milliseconds time{};
    for (int i = 0; i < 500; ++i) {
        if (i == 147)
            history.clear();
        if (i == 260)
            history.ensureCapacity(100);
        if (i % 13 == 0)
            time += 2s;
        auto end = time + (i % 17 == 0 ? 5500ms : 3300ms);
        WorkSpan frame{time, end, {}};
        for (unsigned m = 0; m < frame.values.size(); ++m) {
            frame.values[m].add(i % 19 == 0 ? noReading : double((unsigned(i) / (m + 1) * 11) % 61));
            if (i % 5 == 1)
                frame.values[m].add(noReading);
        }
        if (!history.append(frame))
            return 1;
        history.discardBefore(end - 5min);
        const bool labels = i % 40 != 0, resident = i % 23 != 0;
        for (auto range : {TimeRange{end - 5min, end}, TimeRange{end - 41s, end - 17s},
                           TimeRange{end - 171234ms, end - 30123ms}, TimeRange{end + 1s, end + 30s}})
            if (!matchesBatch(plot, history, range, labels, resident))
                return 1;
        FrameWork work;
        FrameWork::current = &work;
        plot.prepare(history, {end - 17s, end}, labels, resident);
        FrameWork::current = nullptr;
        if (work.plotScans || work.peakReadings)
            return 1;
        time = end;
    }
    history.clear();
    return matchesBatch(plot, history, {0ms, time}, true, true) ? 0 : 1;
}
