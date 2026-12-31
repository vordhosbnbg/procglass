#include "app/WorkloadPlot.hpp"
#include "app/WorkloadGeometry.hpp"

using namespace procglass;
using namespace std::chrono_literals;

namespace {
bool matchesBatch(WorkloadPlot& plot, const IntervalRing<WorkSpan>& history, TimeRange range, bool labels,
                  bool resident) {
    auto visible = plot.prepare(history, range, labels, resident);
    std::array<double, static_cast<unsigned>(WorkMetric::count)> maxima{};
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
        if (labels && (resident || (metric != WorkMetric::resident && metric != WorkMetric::swap))) {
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
bool publishedInstances() {
    WorkloadGeometry geometry;
    std::array<WorkloadInstance, WorkloadGeometry::capacity> device{};
    IntervalRing<WorkSpan> history(WorkloadHistory::frameLimit);
    const auto epoch = Milliseconds{(1LL << 32) - 100000};
    auto time = epoch;
    unsigned sinceUpload = 0;
    for (unsigned i = 0; i < 600; ++i) {
        if (i == 350) {
            // A different member can have exactly the same serials.
            history.clear();
            sinceUpload = 0;
        }
        if (i % 7 == 0)
            time += 1400ms;
        WorkSpan row{time, time + 4s, {}};
        for (unsigned m = 0; m < row.values.size(); ++m) {
            if ((i + m) % 4 != 0)
                row.values[m].add((i * (m + 1)) % 15);
            if ((i + m) % 6 != 0)
                row.values[m].add(noReading);
        }
        if (!history.append(row))
            return false;
        ++sinceUpload;
        time = row.end;
        // The renderer misses a complete capture, then closes and reopens midstream.
        if (i > 120 && i < 221)
            continue;
        const PlotParts all{history.intervals()};
        if (i == 470) {
            geometry = {};
            sinceUpload = all.size();
        }
        unsigned written{};
        const auto upload = [&](unsigned slot, std::span<const WorkloadInstance> batch) {
            if (slot + batch.size() > device.size())
                return;
            std::ranges::copy(batch, device.begin() + slot);
            written += batch.size();
        };
        geometry.publish(history, upload);
        if (written != std::min<std::size_t>(sinceUpload, all.size()))
            return false;
        sinceUpload = written = 0;
        history.discardBefore(all[0].begin + 7ms);
        geometry.publish(history, upload);
        if (written)
            return false;
        const auto oldest = all[0].begin;
        for (auto part : all.parts)
            for (const auto& observed : part) {
                const auto& item = device[history.serialOf(observed) % device.size()];
                const auto offset = static_cast<std::int32_t>(item.begin - static_cast<std::uint32_t>(oldest.count()));
                if (oldest + Milliseconds{std::max(0, offset)} != observed.begin ||
                    item.end != static_cast<std::uint32_t>(observed.end.count()))
                    return false;
                for (unsigned m = 0; m < observed.values.size(); ++m) {
                    const auto& v = observed.values[m];
                    const unsigned bit = 1u << m;
                    if (item.values[m] != v.sum || bool(item.coverage & bit) != bool(v.reported) ||
                        bool(item.coverage & (bit << 8)) != (v.reported < v.expected))
                        return false;
                }
            }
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
    return matchesBatch(plot, history, {0ms, time}, true, true) && publishedInstances() ? 0 : 1;
}
