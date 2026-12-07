#include "app/TimelineView.hpp"
#include "app/Easing.hpp"
#include <algorithm>
#include <cmath>
namespace procglass {
using namespace std::chrono_literals;

Milliseconds timeGridSpacing(Milliseconds duration) {
    constexpr Milliseconds steps[]{100ms, 200ms, 500ms, 1s, 2s, 5s, 10s, 15s, 30s, 60s};
    for (auto step : steps)
        if (duration <= step * 6)
            return step;
    return steps[std::size(steps) - 1];
}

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
    zoom_.reset();
    const auto next = std::clamp(duration, Milliseconds(1s), Milliseconds(5min));
    if (next < duration_ && right_ && anchor_ && (focus_ < *right_ - next || focus_ >= *right_))
        right_ = focus_ + next / 2;
    duration_ = next;
}
void TimelineView::zoomByWheel(double delta, double fraction, Milliseconds latest, Milliseconds oldest, double now,
                               bool animate) {
    if (!std::isfinite(delta) || !std::isfinite(fraction) || delta == 0)
        return;
    fraction = std::clamp(fraction, 0., 1.);
    const auto range = visibleRange(latest, oldest);
    const double current = duration_.count();
    // Accumulate rapid wheel ticks even when no animation frame has elapsed between them.
    const bool continuing = zoom_ && ((delta > 0) == (zoom_->target < zoom_->start));
    const auto base = continuing ? zoom_->target : current;
    const double target = std::clamp(base * std::exp2(-delta / 4.), 1000., 300000.);
    if (!zoom_ && std::lround(target) == duration_.count())
        return;
    zoom_ = Zoom{current,
                 target,
                 now,
                 range.begin.count() + current * fraction,
                 fraction,
                 oldest == 0ms && range.begin < 0ms,
                 following() && fraction == 1.};
    advanceZoom(latest, oldest, now, animate);
}

bool TimelineView::advanceZoom(Milliseconds latest, Milliseconds oldest, double now, bool animate) {
    if (!zoom_)
        return false;
    const auto& z = *zoom_;
    const double progress = animate ? easedProgress(z.time, now) : 1.;
    const double span = progress == 1. ? z.target : z.start * std::pow(z.target / z.start, progress);
    duration_ = Milliseconds{std::lround(span)};
    if (z.followEdge)
        right_.reset();
    else {
        // A pointer over startup padding has no capture timestamp. Bring the first
        // retained sample under it without jumping on the first animated frame.
        const double anchor = std::lerp(z.anchor, std::max(z.anchor, double(oldest.count())), progress);
        const auto anchored = Milliseconds{std::lround(anchor + (1. - z.fraction) * duration_.count())};
        right_ = std::clamp(
            anchored, z.allowStartupPadding && oldest == 0ms ? 0ms : std::min(latest, oldest + duration_), latest);
    }
    if (progress >= 1.)
        zoom_.reset();
    return true;
}
void TimelineView::pan(Milliseconds by, Milliseconds latest, Milliseconds oldest) {
    zoom_.reset();
    right_ = std::clamp(visibleRange(latest, oldest).end + by, std::min(latest, oldest + duration_), latest);
    if (*right_ >= latest)
        follow();
}
void TimelineView::pin(Milliseconds time, Milliseconds right) {
    zoom_.reset();
    anchor_ = focus_ = time;
    right_ = right;
}
void TimelineView::extend(Milliseconds time) {
    if (anchor_)
        focus_ = time;
}

} // namespace procglass
