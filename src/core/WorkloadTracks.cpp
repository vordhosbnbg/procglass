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
void WorkloadTracks::groupMembers(const WorkloadHistory& work, SubjectSlot lane) {
    members_.clear();
    groups_.clear();
    inLane_.assign(work.slots(), 0);
    const auto kind = work.metadata(lane).kind;
    for (SubjectSlot slot = 0; slot < work.slots(); ++slot) {
        const auto& m = work.metadata(slot);
        if (!m.ref.serial || m.kind != kind)
            continue;
        const auto owner = kind == SubjectKind::process ? m.lane : work.owningUnit(slot);
        if (owner == lane) {
            inLane_[slot] = 1;
            members_.push_back(slot);
        }
    }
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
}
void WorkloadTracks::prepare(const WorkloadHistory& work, SubjectRef lane, SubjectRef member) {
    const bool rebuild = revision_ != work.revision() || lane_ != lane;
    if (!rebuild && member_ == member)
        return;
    revision_ = work.revision();
    lane_ = lane;
    member_ = member;
    count_ = 0;
    if (!work.contains(lane)) {
        members_.clear();
        groups_.clear();
        return;
    }
    if (rebuild)
        groupMembers(work, lane.slot);
    if (member.serial && (!work.contains(member) || !inLane_[member.slot]))
        return;
    const bool processes = work.metadata(lane.slot).kind == SubjectKind::process;
    for (std::size_t n = 0; n < work.frameCount(); ++n) {
        const auto& frame = work.frame(n);
        if (frame.end <= frame.begin)
            continue;
        WorkSpan span{frame.begin, frame.end, {}};
        for (const auto& sample : frame.samples) {
            if (!inLane_[sample.subject] || (member.serial && sample.subject != member.slot))
                continue;
            auto& v = span.values;
            v[static_cast<unsigned>(WorkMetric::cpu)].add(sample.cpuCores);
            if (processes)
                v[static_cast<unsigned>(WorkMetric::resident)].add(sample.residentBytes);
            // Task storage accounting can include waited-for children. Never sum it across a job.
            if (!processes || member.serial || sample.subject == lane.slot) {
                v[static_cast<unsigned>(WorkMetric::reads)].add(sample.readRate);
                v[static_cast<unsigned>(WorkMetric::writes)].add(sample.writeRate);
            }
        }
        spans_[count_++] = span;
    }
}
const WorkSpan* WorkloadTracks::at(Milliseconds time) const {
    const auto data = spans();
    const auto it =
        std::partition_point(data.begin(), data.end(), [&](const WorkSpan& span) { return span.end <= time; });
    return it != data.end() && it->begin <= time ? &*it : nullptr;
}
} // namespace procglass
