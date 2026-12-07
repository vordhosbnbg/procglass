#include "app/TimelineView.hpp"

#include <chrono>
using namespace std::chrono_literals;
int main() {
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
