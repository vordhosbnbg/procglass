#include "core/WorkloadTracks.hpp"
#include <cmath>
#include <tuple>

namespace procglass {
void WorkValue::add(double reading) {
    ++expected;
    if (std::isfinite(reading)) {
        ++reported;
        sum += reading;
    }
}
bool WorkloadTracks::groupMembers(const WorkloadHistory& work, SubjectSlot lane) {
    members_.clear();
    groups_.clear();
    inLane_.resize(work.slots());
    const auto kind = work.metadata(lane).kind;
    bool regrouped = false;
    std::uint64_t highest = 0;
    for (SubjectSlot slot = 0; slot < work.slots(); ++slot) {
        const auto& m = work.metadata(slot);
        bool included = false;
        if (m.ref.serial && m.kind == kind)
            included = (kind == SubjectKind::process ? m.lane : work.owningUnit(slot)) == lane;
        // A newly discovered or recycled identity cannot change the sums of any retained older scan.
        if (m.ref.serial && m.ref.serial <= highestSubject_ && included != bool(inLane_[slot]))
            regrouped = true;
        highest = std::max(highest, m.ref.serial);
        inLane_[slot] = included;
        if (included)
            members_.push_back(slot);
    }
    highestSubject_ = highest;
    // A clipped or inaccessible executable cannot establish that two workers ran the same file.
    const auto key = [&](SubjectSlot slot) {
        const auto& m = work.metadata(slot);
        const bool distinct =
            kind == SubjectKind::cgroup || m.executable.empty() || m.executableClipped || m.parent == noSubject;
        return std::tuple{m.parent, std::string_view(m.executable), distinct ? m.ref.serial : std::uint64_t{0}};
    };
    std::ranges::sort(members_, [&](SubjectSlot a, SubjectSlot b) {
        if (key(a) != key(b))
            return key(a) < key(b);
        return work.metadata(a).ref.serial < work.metadata(b).ref.serial;
    });
    for (unsigned i = 0; i < members_.size(); ++i) {
        if (i == 0 || key(members_[i - 1]) != key(members_[i]))
            groups_.push_back({i, 1});
        else
            ++groups_.back().count;
    }
    return regrouped;
}
unsigned WorkloadTracks::prepare(const WorkloadHistory& work, SubjectRef lane, SubjectRef member) {
    const auto kind = work.contains(lane) ? work.metadata(lane.slot).kind : SubjectKind::process;
    const auto count = work.frameCount(kind);
    const auto* latest = count ? &work.frame(count - 1, kind) : nullptr;
    const auto id = latest ? latest->id : 0;
    const auto samples = latest ? latest->samples.size() : 0;
    const bool sameLane = lane_ == lane;
    const bool sameSelection = sameLane && member_ == member;
    if (sameSelection && id == latestId_ && samples == latestSamples_) {
        if (count)
            spans_.discardBefore(work.frame(0, kind).begin);
        return 0;
    }

    // Revisions count capture frames. The unique frame ID verifies that two equal revisions
    // really overlap, including when a different capture is published into the same snapshot.
    const auto added = work.frameRevision(kind) - revision_;
    auto next = std::size_t{0};
    if (sameSelection && valid_ && added < count) {
        const auto& previous = work.frame(count - 1 - added, kind);
        if (previous.id == latestId_ && previous.samples.size() == latestSamples_)
            next = count - added;
    }
    const bool catalogChanged = !sameLane || id != latestId_ || samples != latestSamples_;
    revision_ = work.frameRevision(kind);
    latestId_ = id;
    latestSamples_ = samples;
    lane_ = lane;
    member_ = member;
    valid_ = false;
    if (!work.contains(lane)) {
        members_.clear();
        groups_.clear();
        spans_.clear();
        return 0;
    }
    if (catalogChanged && groupMembers(work, lane.slot))
        next = 0;
    if (member.serial && (!work.contains(member) || !inLane_[member.slot])) {
        spans_.clear();
        return 0;
    }
    spans_.ensureCapacity(work.frameCapacity(kind));
    if (next)
        spans_.discardBefore(work.frame(0, kind).begin);
    else
        spans_.clear();
    valid_ = true;
    unsigned visited = 0;
    const bool processes = kind == SubjectKind::process;
    for (std::size_t n = next; n < count; ++n) {
        const auto& frame = work.frame(n, kind);
        if (frame.end <= frame.begin)
            continue;
        visited += static_cast<unsigned>(frame.samples.size());
        WorkSpan span{frame.begin, frame.end, {}};
        for (const auto& sample : frame.samples) {
            if (!inLane_[sample.subject] || (member.serial && sample.subject != member.slot))
                continue;
            auto& v = span.values;
            v[static_cast<unsigned>(WorkMetric::cpu)].add(sample.cpuCores);
            if (processes) {
                v[static_cast<unsigned>(WorkMetric::resident)].add(sample.residentBytes);
                if (frame.coverage.source != WorkloadCounterSource::windows)
                    v[static_cast<unsigned>(WorkMetric::swap)].add(sample.swapBytes(frame.coverage.source));
            }
            // Only Linux task accounting includes waited-for children.
            if (!processes || frame.coverage.diskCharges || member.serial || sample.subject == lane.slot) {
                v[static_cast<unsigned>(WorkMetric::reads)].add(sample.readRate);
                v[static_cast<unsigned>(WorkMetric::writes)].add(sample.writeRate);
            }
        }
        (void)spans_.append(span);
    }
    return visited;
}
} // namespace procglass
