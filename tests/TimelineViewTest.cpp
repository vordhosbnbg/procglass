#include "app/TimelineView.hpp"

#include <chrono>
#include <cmath>
using namespace std::chrono_literals;
bool liveReveal() {
    procglass::LiveEdge live;
    if (live.advance(8s, 100ms, 0, true) != 8s || live.moving() || live.advance(8100ms, 100ms, .1, true) != 8s ||
        !live.moving())
        return false;
    for (int i = 1; i < 10; ++i)
        if (live.advance(8100ms, 100ms, .1 + .01 * i, true) != 8s + i * 10ms)
            return false;
    // An early arrival retargets from the displayed edge; a late one leaves it at the last measurement.
    if (live.advance(8190ms, 100ms, .19, true) != 8090ms || live.advance(8190ms, 100ms, .235, true) != 8140ms ||
        live.advance(8190ms, 100ms, 1, true) != 8190ms || live.moving())
        return false;
    if (live.advance(18190ms, 10s, 11, true) != 8190ms || live.advance(18190ms, 10s, 16, true) != 13190ms ||
        live.advance(18190ms, 10s, 16, false) != 18190ms || live.moving())
        return false;
    return live.advance(5min, 100ms, 300, true) == 5min && !live.moving();
}

bool liveRevealTinyAdvance() {
    procglass::LiveEdge live;
    constexpr double sample = .1, refresh = .008343623;
    live.advance(8s, 100ms, 0, true);
    live.advance(8100ms, 100ms, sample, true);
    auto edge = live.advance(8101ms, 100ms, sample + 2 * refresh, true);
    if (edge != 8017ms || !live.moving())
        return false;
    for (int frame = 3; frame <= 11; ++frame) {
        const auto next = live.advance(8101ms, 100ms, sample + frame * refresh, true);
        if (next - edge < 7ms || next - edge > 9ms || !live.moving())
            return false;
        edge = next;
    }
    return live.advance(8101ms, 100ms, .202, true) == 8101ms && !live.moving();
}

bool continuousPan() {
    procglass::TimelineView view;
    view.pan(-5s, 80s, 0ms, 1, true);
    view.pan(-5s, 80s, 0ms, 1.04, true);
    const auto leftward = view.visibleRange(80s, 0ms).end;
    if (leftward >= 80s || leftward <= 75s)
        return false;
    view.advanceZoom(80s, 0ms, 1.07, true);
    const auto reversal = view.visibleRange(80s, 0ms).end;
    view.pan(1s, 80s, 0ms, 1.07, true);
    if (view.visibleRange(80s, 0ms).end != reversal)
        return false;
    view.advanceZoom(80s, 0ms, 1.09, true);
    if (view.visibleRange(80s, 0ms).end <= reversal)
        return false;
    view.advanceZoom(80s, 0ms, 2, true);
    if (view.visibleRange(80s, 0ms).end != reversal + 1s)
        return false;
    view.setDuration(1s);
    for (int i = 0; i < 10; ++i)
        view.panByWheel(.001, 80s, 0ms, 3, false);
    return view.visibleRange(80s, 0ms).end == reversal + 1s - 2ms;
}

// Exercise capture time independently of animation time and sampling cadence.
bool continuousZoom() {
    using procglass::Milliseconds;
    procglass::TimelineView v, instant;
    for (auto* view : {&v, &instant}) {
        view->pin(78s, 100s);
        view->extend(81s);
    }
    const double x = .27;
    const auto anchor = 70000 + x * 30000;
    auto anchored = [&](Milliseconds latest) {
        return std::abs(v.visibleRange(latest, 0ms).begin.count() + x * v.duration().count() - anchor) <= 1;
    };
    v.zoomByWheel(1, x, 110s, 0ms, 1, true);
    instant.zoomByWheel(1, x, 110s, 0ms, 1, false);
    if (!v.zooming() || v.duration() != 30s || instant.zooming())
        return false;
    v.advanceZoom(111s, 0ms, 1.04, true);
    if (v.duration() >= 30s || v.duration() <= instant.duration() || !anchored(111s))
        return false;
    v.advanceZoom(112s, 0ms, 1.17, true);
    if (v.duration() != instant.duration() || v.zooming() || !anchored(112s))
        return false;
    v.zoomByWheel(1.5, x, 112s, 0ms, 2, true);
    v.advanceZoom(113s, 0ms, 2.06, true);
    const auto beforeReversal = v.duration();
    v.zoomByWheel(-.25, x, 113s, 0ms, 2.06, true);
    if (v.duration() != beforeReversal || !anchored(113s))
        return false;
    v.advanceZoom(114s, 0ms, 2.08, true);
    if (v.duration() <= beforeReversal || !anchored(114s))
        return false;
    v.advanceZoom(115s, 0ms, 2.09, false);
    if (v.zooming() || !anchored(115s) || v.selection()->begin != 78s || v.selection()->end != 81s)
        return false;
    for (auto target : {12375ms, 12411ms}) {
        v.zoomByWheel(4 * std::log2(double(v.duration().count()) / target.count()), x, 115s, 0ms, 3, false);
        if (v.duration() != target || !anchored(115s))
            return false;
    }
    v.zoomByWheel(1000, x, 400s, 100s, 4, false);
    if (v.duration() != 1s || v.visibleRange(400s, 100s).begin < 100s)
        return false;
    v.zoomByWheel(-1000, x, 400s, 100s, 5, false);
    if (v.duration() != 5min || v.visibleRange(400s, 100s).begin != 100s)
        return false;
    v.follow();
    v.zoomByWheel(1, 1., 410s, 110s, 6, true);
    v.zoomByWheel(1, 1., 410s, 110s, 6, true);
    v.advanceZoom(411s, 111s, 7, true);
    if (!v.following() || v.visibleRange(411s, 111s).end != 411s ||
        v.duration().count() != std::lround(300000 / std::sqrt(2.)))
        return false;
    for (bool animated : {true, false}) {
        procglass::TimelineView touch;
        touch.setDuration(1234ms);
        for (int tick = 0; tick < 10; ++tick) {
            touch.zoomByWheel(.001, .5, 80s, 0ms, tick, animated);
            touch.advanceZoom(80s, 0ms, tick + .2, animated);
        }
        if (touch.duration() != 1232ms)
            return false;
    }
    procglass::TimelineView pages;
    pages.pan(-10s, 100s, 0ms, 1, true);
    pages.pan(-10s, 100s, 0ms, 1, true);
    pages.advanceZoom(101s, 0ms, 1.04, true);
    const auto intermediate = pages.visibleRange(101s, 0ms).end;
    if (intermediate <= 80s || intermediate >= 100s)
        return false;
    pages.advanceZoom(102s, 0ms, 1.05, false);
    if (pages.visibleRange(102s, 0ms).end != 80s || pages.zooming())
        return false;
    procglass::TimelineView startup;
    startup.pin(8s, 9s);
    startup.panFrom(9s, -2s, 14s, 0ms);
    if (startup.following() || startup.visibleRange(14s, 0ms).end != 9s)
        return false;
    startup.panFrom(9s, 3s, 15s, 0ms);
    if (startup.visibleRange(15s, 0ms).end != 12s)
        return false;
    startup.panFrom(9s, -4s, 15s, 0ms);
    if (startup.visibleRange(15s, 0ms).end != 9s || startup.selection()->begin != 8s)
        return false;
    startup.zoomByWheel(1, .8, 14s, 0ms, 1, true);
    startup.advanceZoom(14s, 0ms, 1.06, true);
    startup.zoomByWheel(-1, .8, 14s, 0ms, 1.06, true);
    startup.advanceZoom(15s, 0ms, 1.24, true);
    if (std::abs(startup.visibleRange(15s, 0ms).begin.count() + .8 * startup.duration().count() - 3000) > 1)
        return false;
    v.zoomByWheel(.1, x, 411s, 111s, 8, false);
    return !v.following();
}

int main() {
    if (!liveReveal() || !liveRevealTinyAdvance() || !continuousPan() || !continuousZoom())
        return 1;
    procglass::TimelineView v;
    if (v.visibleRange(100s, 0ms).begin != 70s)
        return 1;
    v.pin(78s, 100s);
    v.extend(72s);
    if (v.visibleRange(110s, 0ms).end != 100s || v.selection()->begin != 72s || v.selection()->end != 78s)
        return 1;
    v.pan(-2min, 110s, 0ms);
    if (v.visibleRange(110s, 0ms).begin != 0ms)
        return 1;
    v.setDuration(5min);
    v.follow();
    if (v.visibleRange(6min, 1min).begin != 1min || v.selection()->begin != 72s)
        return 1;
    v.setDuration(30s);
    v.pan(-60s, 6min, 1min);
    const auto oldest = v.visibleRange(12min, 7min);
    if (oldest.begin != 7min || v.selection()->end != 78s)
        return 1;
    v.setDuration(5min);
    v.pin(430s, 720s);
    v.setDuration(30s);
    const auto detail = v.visibleRange(720s, 420s);
    if (detail.begin > 430s || detail.end <= 430s || v.selection()->begin != 430s)
        return 1;
    v.clearSelection();
    return v.selection().has_value();
}
