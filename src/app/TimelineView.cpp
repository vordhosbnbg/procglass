#include "app/TimelineView.hpp"
#include <algorithm>
namespace procglass {
using namespace std::chrono_literals;

TimeRange TimelineView::visibleRange(Milliseconds latest, Milliseconds oldest) const {
    // A pin made during startup may have blank time to its left. Preserve its screen position.
    const auto firstRight = oldest == 0ms ? 0ms : std::min(latest, oldest + duration_);
    const auto right = std::clamp(right_.value_or(latest), firstRight, latest);
    return {right - duration_, right};
}
std::optional<TimeRange> TimelineView::selection() const {
    if (!anchor_)
        return std::nullopt;
    return TimeRange{std::min(*anchor_, focus_), std::max(*anchor_, focus_)};
}
void TimelineView::setDuration(Milliseconds duration) {
    const auto next = std::clamp(duration, Milliseconds(1s), Milliseconds(5min));
    if (next < duration_ && right_ && anchor_ && (focus_ < *right_ - next || focus_ >= *right_))
        right_ = focus_ + next / 2;
    duration_ = next;
}
void TimelineView::pan(Milliseconds by, Milliseconds latest, Milliseconds oldest) {
    right_ = std::clamp(visibleRange(latest, oldest).end + by, std::min(latest, oldest + duration_), latest);
    if (*right_ >= latest)
        follow();
}
void TimelineView::pin(Milliseconds time, Milliseconds right) {
    anchor_ = focus_ = time;
    right_ = right;
}
void TimelineView::extend(Milliseconds time) {
    if (anchor_)
        focus_ = time;
}

} // namespace procglass
