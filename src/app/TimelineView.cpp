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

Milliseconds LiveEdge::advance(Milliseconds latest, Milliseconds period, double now, bool animate) {
    const auto delta = latest - target_;
    if (!animate || target_.count() < 0 || delta < 0ms || delta > 2 * period) {
        shown_ = target_ = latest;
        return shown_;
    }
    const auto elapsed = now - since_;
    if (moving()) {
        const auto progress = std::clamp(elapsed * 1000. / travel_.count(), 0., 1.);
        shown_ = start_ + Milliseconds{std::lround((target_ - start_).count() * progress)};
    }
    if (delta > 0ms) {
        // A small advance can arrive while most of the previous interval is still unrevealed.
        const auto remaining =
            moving() ? std::chrono::ceil<Milliseconds>(travel_ - std::chrono::duration<double>{elapsed}) : 0ms;
        start_ = shown_;
        target_ = latest;
        since_ = now;
        travel_ = std::min(std::max(delta, remaining), period);
    }
    return shown_;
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
    zoomRemainder_ = 0;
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
    const bool continuing = zoom_ && std::holds_alternative<PointerAnchor>(zoom_->placement) &&
                            ((delta > 0) == (zoom_->target < zoom_->start));
    const auto base = continuing ? zoom_->target : current + zoomRemainder_;
    const double target = std::clamp(base * std::exp2(-delta / 4.), 1000., 300000.);
    if (!zoom_ && std::lround(target) == duration_.count()) {
        // Accumulate touchpad travel smaller than one capture timestamp without scheduling a frame.
        zoomRemainder_ = target - current;
        return;
    }
    zoomRemainder_ = 0;
    zoom_ = Zoom{current, target, now, following() && fraction == 1.,
                 PointerAnchor{range.begin.count() + current * fraction, fraction, oldest == 0ms && range.begin < 0ms}};
    advanceZoom(latest, oldest, now, animate);
}

Milliseconds TimelineView::targetDuration() const {
    return zoom_ ? Milliseconds{std::lround(zoom_->target)} : duration_;
}
void TimelineView::easeNavigationFrom(TimeRange previous, Milliseconds latest, Milliseconds oldest, double now,
                                      bool animate) {
    const auto target = visibleRange(latest, oldest);
    if (!animate || (previous.begin == target.begin && previous.end == target.end))
        return;
    zoom_ = Zoom{double((previous.end - previous.begin).count()), double(duration_.count()), now, following(),
                 RightEdgeMotion{previous.end, target.end}};
    advanceZoom(latest, oldest, now, true);
}

bool TimelineView::advanceZoom(Milliseconds latest, Milliseconds oldest, double now, bool animate) {
    if (!zoom_)
        return false;
    const auto& z = *zoom_;
    const double progress = animate ? easedProgress(z.time, now) : 1.;
    const double span = progress == 1. ? z.target : z.start * std::pow(z.target / z.start, progress);
    duration_ = Milliseconds{std::lround(span)};
    const auto* edges = std::get_if<RightEdgeMotion>(&z.placement);
    if (z.followEdge && (!edges || progress >= 1.))
        right_.reset();
    else if (edges) {
        const auto target = z.followEdge ? latest : edges->target;
        right_ = Milliseconds{std::lround(std::lerp(double(edges->start.count()), double(target.count()), progress))};
    } else {
        const auto& pointer = std::get<PointerAnchor>(z.placement);
        // A pointer over startup padding has no capture timestamp. Bring the first
        // retained sample under it without jumping on the first animated frame.
        const double anchor =
            std::lerp(pointer.captureTime, std::max(pointer.captureTime, double(oldest.count())), progress);
        const auto anchored = Milliseconds{std::lround(anchor + (1. - pointer.fraction) * duration_.count())};
        right_ = std::clamp(anchored,
                            pointer.allowStartupPadding && oldest == 0ms ? 0ms : std::min(latest, oldest + duration_),
                            latest);
    }
    if (progress >= 1.) {
        zoomRemainder_ = z.target - duration_.count();
        zoom_.reset();
    }
    return true;
}
void TimelineView::pan(Milliseconds by, Milliseconds latest, Milliseconds oldest, double now, bool animate) {
    if (by == 0ms)
        return;
    advanceZoom(latest, oldest, now, animate);
    const auto previous = visibleRange(latest, oldest);
    auto origin = previous.end;
    if (animate && zoom_ && zoom_->start == zoom_->target)
        if (const auto* edges = std::get_if<RightEdgeMotion>(&zoom_->placement)) {
            const auto target = zoom_->followEdge ? latest : edges->target;
            if ((target > origin && by > 0ms) || (target < origin && by < 0ms))
                origin = target;
        }
    panFrom(origin, by, latest, oldest);
    easeNavigationFrom(previous, latest, oldest, now, animate);
}
void TimelineView::panFrom(Milliseconds origin, Milliseconds by, Milliseconds latest, Milliseconds oldest) {
    zoom_.reset();
    // A pin can precede the first full viewport. An older-directed grab at that
    // boundary must preserve the startup padding already visible when it began.
    const auto full = std::min(latest, oldest + duration_);
    const auto earliest = oldest == 0ms ? std::min(origin, full) : full;
    right_ = std::clamp(origin + by, earliest, latest);
    if (*right_ >= latest)
        follow();
}
void TimelineView::panByWheel(double delta, Milliseconds latest, Milliseconds oldest, double now, bool animate) {
    const double by = panRemainder_ - delta * duration_.count() / 5.;
    const Milliseconds step{std::lround(by)};
    panRemainder_ = by - step.count();
    pan(step, latest, oldest, now, animate);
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
