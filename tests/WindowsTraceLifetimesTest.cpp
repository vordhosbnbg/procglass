#include "collect/windows/TraceLifetimes.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

namespace {
using namespace procglass::windows;

bool generations(TraceLifetimes& trace) {
    // The same PID is born twice. A thread ID changes owners in between.
    std::array events{TraceBoundary{10, 7, 0, true},  TraceBoundary{60, 7, 0, true},  TraceBoundary{12, 7, 7, true},
                      TraceBoundary{20, 7, 7, false}, TraceBoundary{25, 7, 0, false}, TraceBoundary{27, 8, 0, true},
                      TraceBoundary{30, 8, 7, true},  TraceBoundary{40, 8, 7, false}, TraceBoundary{41, 8, 0, false},
                      TraceBoundary{60, 7, 7, true},  TraceBoundary{80, 7, 7, false}, TraceBoundary{80, 7, 0, false}};
    for (unsigned i = 0; i < events.size(); ++i) {
        trace.reset(10, 81);
        for (auto event : events)
            trace.record(event);
        if (trace.processAt(7, 12) || trace.ownerAt(7, 12) || !trace.lifetimes().empty())
            return false;
        if (trace.finish() != TraceFailure::none || trace.finish() != TraceFailure::none ||
            trace.lifetimes().size() != 6)
            return false;
        if (trace.ownerAt(7, 12) != TraceLifetime{10, 25, 7, 0} ||
            trace.ownerAt(7, 35) != TraceLifetime{27, 41, 8, 0} ||
            trace.ownerAt(7, 79) != TraceLifetime{60, 80, 7, 0} ||
            trace.threadAt(7, 60) != TraceLifetime{60, 80, 7, 7} || trace.ownerAt(7, 11) || trace.ownerAt(7, 20) ||
            trace.ownerAt(7, 40) || trace.processAt(7, 25) || trace.processAt(7, 59) || trace.processAt(7, 80) ||
            trace.threadAt(0, 60) || trace.processAt(0, 60) || trace.ownerAt(99, 60))
            return false;
        std::rotate(events.begin(), events.begin() + 1, events.end());
    }
    return true;
}

bool partial(TraceLifetimes& trace) {
    trace.reset(10, 90);
    trace.record({9, 1, 0, true});
    trace.record({20, 1, 0, false});
    trace.record({11, 1, 45, true});
    trace.record({19, 1, 45, false});
    trace.record({30, 1, 0, true});
    trace.record({40, 1, 0, false});
    trace.record({50, 1, 0, true});
    trace.record({60, 1, 0, false});
    trace.record({39, 1, 45, true});
    trace.record({51, 1, 45, false}); // spans PID reuse
    trace.record({70, 1, 0, true});
    trace.record({90, 1, 0, false});
    return trace.finish() == TraceFailure::none && trace.lifetimes().size() == 4 && !trace.processAt(1, 15) &&
           trace.threadAt(45, 15) && !trace.ownerAt(45, 15) && !trace.ownerAt(45, 39) && !trace.ownerAt(45, 50) &&
           !trace.processAt(1, 72);
}

bool conflicts(TraceLifetimes& trace) {
    trace.reset(0, 100);
    trace.record({1, 1, 4, true});
    trace.record({2, 2, 4, true});
    trace.record({3, 2, 4, false});
    trace.record({4, 1, 4, false});
    trace.record({5, 1, 4, true});
    trace.record({6, 2, 4, false}); // owner changed without a start
    trace.record({7, 1, 4, true});
    trace.record({8, 1, 4, false});
    trace.record({8, 1, 4, true}); // indistinguishable generations
    trace.record({9, 1, 4, false});
    trace.record({11, 1, 0, true});
    trace.record({11, 1, 0, true});
    trace.record({14, 1, 0, false});
    trace.record({20, 1, 0, true});
    trace.record({21, 1, 0, true});
    trace.record({22, 1, 0, false});
    trace.record({25, 1, 0, true});
    trace.record({26, 1, 0, false});
    trace.record({26, 1, 0, false});
    trace.record({40, 1, 4, true});
    trace.record({43, 1, 4, false});
    return trace.finish() == TraceFailure::none && trace.lifetimes().size() == 1 &&
           trace.threadAt(4, 41) == TraceLifetime{40, 43, 1, 4};
}

bool loss(TraceLifetimes& trace) {
    trace.reset(0, 100);
    trace.record({1, 5, 0, true});
    trace.record({3, 5, 6, true});
    trace.record({6, 5, 6, false});
    trace.record({8, 5, 0, false});
    trace.record({10, 5, 0, true});
    trace.record({12, 5, 6, true});
    trace.record({33, 5, 6, false});
    trace.record({35, 5, 0, false});
    trace.record({36, 5, 6, true});
    trace.record({39, 5, 6, false});
    trace.record({40, 5, 0, true}); // start lost before another generation
    trace.record({43, 5, 6, true});
    trace.record({50, 5, 0, true});
    trace.record({52, 5, 6, true});
    trace.record({56, 5, 6, false});
    trace.record({60, 5, 0, false});
    trace.record({20, 8, 0, true});
    trace.record({21, 8, 0, false});
    // A gap can be reported after later records have already arrived.
    trace.gap({25, 30});
    trace.gap({24, 25});
    trace.gap({20, 27});
    trace.gap({44, 50});
    trace.gap({100, 110});
    if (trace.finish() != TraceFailure::none || trace.lifetimes().size() != 5 || !trace.ownerAt(6, 4) ||
        trace.processAt(5, 15) || trace.threadAt(6, 15) || trace.processAt(8, 20) || !trace.threadAt(6, 37) ||
        trace.ownerAt(6, 37) || trace.ownerAt(6, 54) != TraceLifetime{50, 60, 5, 0})
        return false;
    trace.invalidate(TraceFailure::unlocatedLoss);
    return trace.finish() == TraceFailure::unlocatedLoss && !trace.ownerAt(6, 54) && trace.lifetimes().empty();
}

bool bounds(TraceLifetimes& trace) {
    trace.reset(100, 100);
    if (trace.finish() != TraceFailure::invalidWindow)
        return false;
    trace.reset(0, 100);
    trace.gap({5, 5});
    if (trace.finish() != TraceFailure::unlocatedLoss)
        return false;
    trace.reset(0, 100);
    trace.record({1, 0, 12, true});
    if (trace.finish() != TraceFailure::invalidRecord)
        return false;
    trace.reset(0, 100);
    for (std::size_t i = 0; i <= TraceLifetimes::maxGaps; ++i)
        trace.gap({1, 10});
    if (trace.finish() != TraceFailure::gapOverflow)
        return false;
    for (bool overflow : {false, true}) {
        trace.reset(0, 1000000);
        for (std::uint32_t i = 0; i < TraceLifetimes::maxEvents; ++i)
            trace.record({i, 1, 0, i % 2 == 0});
        if (overflow)
            trace.record({500000, 1, 0, true});
        if (trace.finish() != (overflow ? TraceFailure::eventOverflow : TraceFailure::none) ||
            trace.lifetimes().size() != (overflow ? 0 : TraceLifetimes::maxEvents / 2))
            return false;
    }
    trace.reset(0, 1);
    return trace.finish() == TraceFailure::none && trace.lifetimes().empty();
}
} // namespace

int main() {
    TraceLifetimes trace;
    for (auto [name, test] :
         {std::pair{"generations", generations}, std::pair{"partial", partial}, std::pair{"conflicts", conflicts},
          std::pair{"loss", loss}, std::pair{"bounds", bounds}}) {
        if (!test(trace)) {
            std::fprintf(stderr, "Failed lifetime check for %s\n", name);
            return 1;
        }
    }
    return 0;
}
