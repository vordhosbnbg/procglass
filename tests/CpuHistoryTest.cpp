#include "core/CpuHistory.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>

using namespace std::chrono_literals;

struct CountedInterval {
    procglass::Milliseconds begin{}, end{};
    int value{};
    static inline unsigned copies{};
    CountedInterval() = default;
    CountedInterval(procglass::Milliseconds begin, procglass::Milliseconds end, int value)
        : begin(begin), end(end), value(value) {}
    CountedInterval(const CountedInterval&) = default;
    CountedInterval& operator=(const CountedInterval& other) {
        begin = other.begin;
        end = other.end;
        value = other.value;
        ++copies;
        return *this;
    }
};

bool incrementalPublication() {
    using Ring = procglass::IntervalRing<CountedInterval>;
    Ring source(4), reader(0);
    const auto append = [&](int i) { return source.append({i * 10ms, (i + 1) * 10ms, i}); };
    const auto publish = [&](unsigned expectedCopies) {
        CountedInterval::copies = 0;
        reader = source;
        if (CountedInterval::copies != expectedCopies)
            return false;
        for (auto part : source.intervals())
            for (const auto& interval : part) {
                const auto* copy = reader.at(interval.begin);
                if (!copy || copy == &interval || copy->begin != interval.begin || copy->end != interval.end ||
                    copy->value != interval.value)
                    return false;
            }
        return true;
    };
    for (int i = 0; i < 4; ++i)
        if (!append(i))
            return false;
    if (!publish(4) || !append(4) || !publish(1) || reader.at(0ms))
        return false;
    source.discardBefore(15ms);
    if (!publish(0) || reader.at(14ms))
        return false;
    const auto delayed = reader;
    for (int i = 5; i < 12; ++i)
        if (!append(i))
            return false;
    if (!publish(4) || !delayed.at(15ms) || reader.at(15ms))
        return false;
    source.ensureCapacity(7);
    if (!append(12) || !publish(5))
        return false;
    // A reader may itself be edited or receive an independent capture at identical timestamps.
    reader.discardBefore(105ms);
    if (!publish(5))
        return false;
    Ring replacement(7);
    if (!replacement.append({80ms, 90ms, -1}))
        return false;
    source = replacement;
    if (!publish(1) || reader.at(80ms)->value != -1 || reader.at(100ms))
        return false;
    source.discardBefore(5s);
    return publish(0) && !reader.at(80ms);
}

int main() {
    if (!incrementalPublication()) {
        std::cerr << "Incremental publication changed history or recopied retained records\n";
        return 1;
    }
    procglass::CpuHistory history(2);
    if (!history.append({0ms, 1000ms, 0.0}) || !history.append({1500ms, 3500ms, 0.75})) {
        std::cerr << "Valid history with a gap was rejected\n";
        return 1;
    }
    const auto full = history.summarize(0ms, 3500ms);
    const auto cut = history.summarize(500ms, 2000ms);
    if (full.covered != 3000ms || full.meanBusyFraction != 0.5 || cut.covered != 1000ms ||
        cut.meanBusyFraction != 0.375 || history.summarize(1000ms, 1500ms).meanBusyFraction ||
        history.summarize(0ms, 1000ms).meanBusyFraction != 0.0) {
        std::cerr << "Duration-weighted CPU averages, gaps, or half-open interval boundaries are wrong\n";
        return 1;
    }
    if (history.append({3000ms, 4000ms, 0.2}) || history.append({4000ms, 4000ms, 0.2}) ||
        history.append({3500ms, 4000ms, std::numeric_limits<double>::quiet_NaN()}) ||
        history.append({3500ms, 4000ms, 1.1}) || history.summarize(0ms, 3500ms).covered != 3000ms) {
        std::cerr << "Invalid sample changed history\n";
        return 1;
    }
    if (!history.append({3500ms, 3600ms, 1.0}) || history.summarize(0ms, 1500ms).meanBusyFraction ||
        history.summarize(0ms, 4000ms).covered != 2100ms) {
        std::cerr << "Eviction did not preserve the newest intervals\n";
        return 1;
    }
    procglass::CpuHistory empty(0);
    if (empty.append({0ms, 1ms, 1.0}) || empty.summarize(0ms, 1ms).meanBusyFraction) {
        return 1;
    }
    procglass::CpuHistory ring(3);
    for (int i = 0; i < 30; ++i) {
        const auto start = i * 1s;
        if (!ring.append({start, start + 500ms, 0.5})) {
            return 1;
        }
        int oldest = std::max(0, i - 2);
        for (const auto segment : ring.intervals()) {
            for (const auto& interval : segment) {
                if (interval.begin != oldest++ * 1s) {
                    std::cerr << "Wraparound changed chronological order\n";
                    return 1;
                }
            }
        }
        if (oldest != i + 1) {
            return 1;
        }
    }
    const auto clipped = ring.summarize(27250ms, 29250ms);
    if (clipped.covered != 1000ms || clipped.meanBusyFraction != 0.5) {
        std::cerr << "Clipping across the wrapped buffer lost coverage\n";
        return 1;
    }
    return 0;
}
